/*
 * SPDX-FileCopyrightText: 2024 Fabio Bas <ctrlaltca@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QBuffer>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QMimeData>
#include <QStringDecoder>
#include <QUrl>
#include <QtEndian>

#include "rdpcliprdr.h"
#include "rdpsession.h"
#include <freerdp/utils/cliprdr_utils.h>
#include <freerdp/version.h>
#include <winpr/image.h>

#include <utility>

#include "krdc_debug.h"

static void cliprdr_format_free(CLIPRDR_FORMAT *formats, size_t count)
{
    if (!formats) {
        return;
    }

    for (size_t x = 0; x < count; x++) {
        free(formats[x].formatName);
    }

    delete[] formats;
}

RdpClipboard *RdpClipboard::from(CliprdrClientContext *cliprdr)
{
    return reinterpret_cast<RdpClipboard *>(cliprdr_file_context_get_context(reinterpret_cast<CliprdrFileContext *>(cliprdr->custom)));
}

bool RdpClipboard::exchangeAllowed() const
{
    return m_krdp->session->clipboardExchangeAllowed();
}

namespace
{
// WinPR doesn't lock wClipboard itself; the GUI and cliprdr channel threads both use it.
class ClipboardLocker
{
public:
    explicit ClipboardLocker(wClipboard *clipboard)
        : m_clipboard(clipboard)
    {
        ClipboardLock(m_clipboard);
    }
    ~ClipboardLocker()
    {
        ClipboardUnlock(m_clipboard);
    }
    Q_DISABLE_COPY_MOVE(ClipboardLocker)

private:
    wClipboard *m_clipboard;
};

// Qt's Format_RGB32 leaves the alpha byte undefined; a zero alpha byte makes
// several Windows decoders treat the bitmap as fully transparent.
QImage toOpaqueRgb32(const QImage &image)
{
    QImage converted = image.convertToFormat(QImage::Format_RGB32);
    if (converted.isNull()) {
        return converted;
    }
    for (int y = 0; y < converted.height(); ++y) {
        uchar *line = converted.scanLine(y);
        for (int x = 0; x < converted.width(); ++x) {
            line[x * 4 + 3] = 0xFF;
        }
    }
    return converted;
}

// Decode a CF_DIB / CF_DIBV5 payload (40 or 124 byte header, optionally
// BI_JPEG / BI_PNG compressed) into a QImage.
QImage dibToQImage(const BYTE *data, UINT32 size)
{
    if (size < sizeof(WINPR_BITMAP_INFO_HEADER)) {
        return QImage();
    }

    const auto *bmi = reinterpret_cast<const WINPR_BITMAP_INFO_HEADER *>(data);

    if (bmi->biCompression == BI_JPEG || bmi->biCompression == BI_PNG) {
        UINT32 headerSize = bmi->biSize;
        if (headerSize > size) {
            return QImage();
        }
        return QImage::fromData(data + headerSize, size - headerSize);
    }

    WINPR_BITMAP_FILE_HEADER bmpHeader;
    bmpHeader.bfType[0] = 'B';
    bmpHeader.bfType[1] = 'M';

    UINT32 pixelDataSize = bmi->biSizeImage;
    if (pixelDataSize == 0 && (bmi->biCompression == BI_RGB || bmi->biCompression == BI_BITFIELDS)) {
        UINT32 rowSize = ((bmi->biWidth * bmi->biBitCount + 31) / 32) * 4;
        pixelDataSize = rowSize * abs(static_cast<INT32>(bmi->biHeight));
    }

    UINT32 colorTableSize = 0;
    if (bmi->biCompression == BI_BITFIELDS && bmi->biSize == sizeof(WINPR_BITMAP_INFO_HEADER)) {
        colorTableSize = 3 * sizeof(UINT32); // color masks, which larger headers include
    } else if (bmi->biBitCount == 1 || bmi->biBitCount == 4 || bmi->biBitCount == 8) {
        const UINT32 maxColors = 1U << bmi->biBitCount;
        const UINT32 colors = bmi->biClrUsed == 0 ? maxColors : std::min(bmi->biClrUsed, maxColors);
        colorTableSize = colors * sizeof(UINT32);
    }

    bmpHeader.bfOffBits = sizeof(WINPR_BITMAP_FILE_HEADER) + bmi->biSize + colorTableSize;
    bmpHeader.bfSize = bmpHeader.bfOffBits + pixelDataSize;
    bmpHeader.bfReserved1 = 0;
    bmpHeader.bfReserved2 = 0;

    QByteArray bmp;
    bmp.append(reinterpret_cast<const char *>(&bmpHeader), sizeof(bmpHeader));
    UINT32 copySize = std::min(size, UINT32(bmpHeader.bfSize - sizeof(bmpHeader)));
    bmp.append(reinterpret_cast<const char *>(data), copySize);

    return QImage::fromData(bmp, "BMP");
}

// Encode a QImage as a 32bpp bottom-up CF_DIB (40 byte header).
QByteArray qImageToDib(const QImage &image)
{
    QImage converted = toOpaqueRgb32(image);
    if (converted.isNull()) {
        return QByteArray();
    }

    WINPR_BITMAP_INFO_HEADER bi;
    memset(&bi, 0, sizeof(bi));
    bi.biSize = sizeof(WINPR_BITMAP_INFO_HEADER);
    bi.biWidth = converted.width();
    bi.biHeight = converted.height();
    bi.biPlanes = 1;
    bi.biBitCount = 32;
    bi.biCompression = BI_RGB;
    bi.biSizeImage = converted.width() * converted.height() * 4;

    QByteArray result;
    result.resize(sizeof(WINPR_BITMAP_INFO_HEADER) + bi.biSizeImage);
    memcpy(result.data(), &bi, sizeof(bi));

    BYTE *pixelDest = reinterpret_cast<BYTE *>(result.data()) + sizeof(bi);
    for (int y = converted.height() - 1; y >= 0; y--) {
        const BYTE *srcRow = converted.constScanLine(y);
        memcpy(pixelDest, srcRow, converted.width() * 4);
        pixelDest += converted.width() * 4;
    }

    return result;
}

// Encode a QImage as a CF_DIBV5 payload (124 byte BITMAPV5HEADER). DIBV5 is
// the canonical image clipboard format on modern Windows; legacy apps request
// CF_DIB, which we serve through a synthesizer.
QByteArray qImageToDibV5(const QImage &image)
{
    QImage converted = toOpaqueRgb32(image);
    if (converted.isNull()) {
        return QByteArray();
    }

    const UINT32 headerSize = 124;
    const UINT32 pixelDataSize = converted.width() * converted.height() * 4;

    QByteArray result;
    result.resize(headerSize + pixelDataSize);
    memset(result.data(), 0, headerSize);

    BYTE *h = reinterpret_cast<BYTE *>(result.data());
    memcpy(h, &headerSize, sizeof(UINT32)); // bV5Size
    INT32 width = converted.width();
    INT32 height = converted.height(); // positive = bottom-up, matches qImageToDib
    memcpy(h + 4, &width, sizeof(INT32)); // bV5Width
    memcpy(h + 8, &height, sizeof(INT32)); // bV5Height
    UINT16 planes = 1;
    UINT16 bitCount = 32;
    memcpy(h + 12, &planes, sizeof(UINT16)); // bV5Planes
    memcpy(h + 14, &bitCount, sizeof(UINT16)); // bV5BitCount
    UINT32 compression = BI_RGB;
    memcpy(h + 16, &compression, sizeof(UINT32)); // bV5Compression
    memcpy(h + 20, &pixelDataSize, sizeof(UINT32)); // bV5SizeImage

    BYTE *pixelDest = h + headerSize;
    for (int y = converted.height() - 1; y >= 0; y--) {
        const BYTE *srcRow = converted.constScanLine(y);
        memcpy(pixelDest, srcRow, converted.width() * 4);
        pixelDest += converted.width() * 4;
    }

    return result;
}

// Wrap a HTML fragment in the CF_HTML clipboard format (the version Windows
// rich-text applications expect).
QByteArray encodeHtmlClipboardFormat(const QString &html)
{
    QByteArray fragment = html.toUtf8();
    const char headerFmt[] =
        "Version:0.9\n"
        "StartHTML:%010u\n"
        "EndHTML:%010u\n"
        "StartFragment:%010u\n"
        "EndFragment:%010u\n"
        "StartSelection:%010u\n"
        "EndSelection:%010u\n";

    const char *prefix = "<html><body>\n<!--StartFragment-->";
    const char *suffix = "<!--EndFragment-->\n</body></html>";

    char header[256];
    snprintf(header, sizeof(header), headerFmt, 0U, 0U, 0U, 0U, 0U, 0U);
    UINT32 headerLen = strlen(header);

    UINT32 startHtml = headerLen;
    UINT32 startFragment = headerLen + strlen(prefix);
    UINT32 endFragment = startFragment + fragment.size();
    UINT32 endHtml = endFragment + strlen(suffix);

    snprintf(header, sizeof(header), headerFmt, startHtml, endHtml, startFragment, endFragment, startFragment, endFragment);

    QByteArray result;
    result.resize(endHtml);
    memcpy(result.data(), header, headerLen);
    UINT32 offset = headerLen;
    memcpy(result.data() + offset, prefix, strlen(prefix));
    offset += strlen(prefix);
    memcpy(result.data() + offset, fragment.data(), fragment.size());
    offset += fragment.size();
    memcpy(result.data() + offset, suffix, strlen(suffix));

    return result;
}

QString decodeHtmlClipboardFormat(const BYTE *data, UINT32 size)
{
    QByteArray buf(reinterpret_cast<const char *>(data), size);
    int startFragment = -1;
    int endFragment = -1;

    const QList<QByteArray> lines = buf.split('\n');
    for (const QByteArray &line : lines) {
        if (line.startsWith("StartFragment:")) {
            startFragment = line.mid(14).trimmed().toInt();
        } else if (line.startsWith("EndFragment:")) {
            endFragment = line.mid(12).trimmed().toInt();
        }
    }

    if (startFragment >= 0 && endFragment >= startFragment && endFragment <= buf.size()) {
        return QString::fromUtf8(buf.mid(startFragment, endFragment - startFragment));
    }

    int bodyStart = buf.indexOf("<body");
    if (bodyStart < 0) {
        bodyStart = buf.indexOf("<html");
    }
    if (bodyStart >= 0) {
        return QString::fromUtf8(buf.mid(bodyStart));
    }

    return QString::fromUtf8(buf);
}

// Convert a CF_DIBV5 payload to CF_DIB. WinPR's built-in DIB<->DIBV5
// synthesizers are only compiled in when WINPR_UTILS_IMAGE_DIBv5 is defined,
// so register Qt-backed ones; ClipboardRegisterSynthesizer overwrites an
// existing entry, which keeps this deterministic for any libwinpr build.
void *synthesizeDibFromDibV5(wClipboard * /*clipboard*/, UINT32 /*formatId*/, const void *data, UINT32 *pSize)
{
    if (!data || !pSize) {
        return nullptr;
    }

    QByteArray dib = qImageToDib(dibToQImage(static_cast<const BYTE *>(data), *pSize));
    if (dib.isEmpty()) {
        *pSize = 0;
        return nullptr;
    }

    void *result = malloc(dib.size());
    if (!result) {
        *pSize = 0;
        return nullptr;
    }
    memcpy(result, dib.constData(), dib.size());
    *pSize = UINT32(dib.size());
    return result;
}

void *synthesizePngFromDibV5(wClipboard * /*clipboard*/, UINT32 /*formatId*/, const void *data, UINT32 *pSize)
{
    if (!data || !pSize) {
        return nullptr;
    }

    QImage image = dibToQImage(static_cast<const BYTE *>(data), *pSize);
    if (image.isNull()) {
        *pSize = 0;
        return nullptr;
    }

    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    if (!image.save(&buffer, "PNG") || png.isEmpty()) {
        *pSize = 0;
        return nullptr;
    }

    void *result = malloc(png.size());
    if (!result) {
        *pSize = 0;
        return nullptr;
    }
    memcpy(result, png.constData(), png.size());
    *pSize = UINT32(png.size());
    return result;
}
} // namespace

UINT RdpClipboard::onSendClientFormatList(CliprdrClientContext *cliprdr)
{
    if (!cliprdr) {
        return ERROR_INVALID_PARAMETER;
    }

    auto kclip = from(cliprdr);
    WINPR_ASSERT(kclip);

    ClipboardLocker lock(kclip->m_clipboard);
    UINT32 *pFormatIds = nullptr;
    UINT32 numFormats = ClipboardGetFormatIds(kclip->m_clipboard, &pFormatIds);
    auto formats = new CLIPRDR_FORMAT[numFormats];
    UINT32 count = 0;

    if (!formats) {
        free(pFormatIds);
        cliprdr_format_free(formats, numFormats);
        return ERROR_INTERNAL_ERROR;
    }

    // When the text is offered as CF_UNICODETEXT, leave out the ANSI formats
    // and CF_LOCALE. WinPR would fill them with UTF-8 or escaped text marked as
    // en-US, while Windows synthesizes them from CF_UNICODETEXT in the code
    // page of the server.
    bool haveUnicodeText = false;
    for (UINT32 index = 0; index < numFormats; index++) {
        haveUnicodeText = haveUnicodeText || (pFormatIds[index] == CF_UNICODETEXT);
    }

    for (UINT32 index = 0; index < numFormats; index++) {
        UINT32 formatId = pFormatIds[index];
        // WinPR reports its internal CF_RAW format for an empty clipboard;
        // the protocol announces that as an empty format list instead.
        if (formatId == CF_RAW) {
            continue;
        }
        if (haveUnicodeText && ((formatId == CF_TEXT) || (formatId == CF_OEMTEXT) || (formatId == CF_LOCALE))) {
            continue;
        }

        const char *formatName = ClipboardGetFormatName(kclip->m_clipboard, formatId);
        CLIPRDR_FORMAT &format = formats[count++];
        format.formatId = formatId;
        format.formatName = nullptr;

        if ((formatId > CF_MAX) && formatName) {
            format.formatName = _strdup(formatName);

            if (!format.formatName) {
                free(pFormatIds);
                cliprdr_format_free(formats, count);
                return ERROR_INTERNAL_ERROR;
            }
        }
    }

    CLIPRDR_FORMAT_LIST formatList = {};
    formatList.common.msgType = CB_FORMAT_LIST;
    formatList.common.msgFlags = 0;
    formatList.numFormats = count;
    formatList.formats = formats;

    if (!cliprdr->ClientFormatList) {
        free(pFormatIds);
        cliprdr_format_free(formats, count);
        return ERROR_INTERNAL_ERROR;
    }

    auto rc = cliprdr->ClientFormatList(cliprdr, &formatList);
    free(pFormatIds);
    cliprdr_format_free(formats, count);
    return rc;
}

UINT RdpClipboard::onSendClientFormatListResponse(CliprdrClientContext *cliprdr, bool ok)
{
    if (!cliprdr || !cliprdr->ClientFormatListResponse) {
        return ERROR_INVALID_PARAMETER;
    }

    CLIPRDR_FORMAT_LIST_RESPONSE response = {};
    response.common.msgType = CB_FORMAT_LIST_RESPONSE;
    response.common.msgFlags = ok ? CB_RESPONSE_OK : CB_RESPONSE_FAIL;
    return cliprdr->ClientFormatListResponse(cliprdr, &response);
}

UINT RdpClipboard::onSendClientFormatDataRequest(CliprdrClientContext *cliprdr, UINT32 formatId)
{
    auto kclip = from(cliprdr);
    WINPR_ASSERT(kclip);

    if (!cliprdr->ClientFormatDataRequest) {
        return ERROR_INVALID_PARAMETER;
    }
    if (!kclip->exchangeAllowed()) {
        return CHANNEL_RC_OK;
    }

    CLIPRDR_FORMAT_DATA_REQUEST formatDataRequest = {};
    formatDataRequest.common.msgType = CB_FORMAT_DATA_REQUEST;
    formatDataRequest.common.msgFlags = 0;
    formatDataRequest.requestedFormatId = formatId;

    kclip->m_requestedFormatId = formatId;
    return cliprdr->ClientFormatDataRequest(cliprdr, &formatDataRequest);
}

UINT RdpClipboard::onSendClientCapabilities(CliprdrClientContext *cliprdr)
{
    if (!cliprdr || !cliprdr->ClientCapabilities) {
        return ERROR_INVALID_PARAMETER;
    }

    CLIPRDR_GENERAL_CAPABILITY_SET generalCapabilitySet;
    CLIPRDR_CAPABILITIES capabilities;
    capabilities.cCapabilitiesSets = 1;
    capabilities.capabilitySets = reinterpret_cast<CLIPRDR_CAPABILITY_SET *>(&(generalCapabilitySet));
    generalCapabilitySet.capabilitySetType = CB_CAPSTYPE_GENERAL;
    generalCapabilitySet.capabilitySetLength = 12;
    generalCapabilitySet.version = CB_CAPS_VERSION_2;
    generalCapabilitySet.generalFlags = CB_USE_LONG_FORMAT_NAMES | CB_STREAM_FILECLIP_ENABLED | CB_FILECLIP_NO_FILE_PATHS;
    return cliprdr->ClientCapabilities(cliprdr, &capabilities);
}

UINT RdpClipboard::onMonitorReady(CliprdrClientContext *cliprdr, const CLIPRDR_MONITOR_READY *monitorReady)
{
    if (!cliprdr || !monitorReady) {
        return ERROR_INVALID_PARAMETER;
    }

    UINT rc;
    if ((rc = onSendClientCapabilities(cliprdr)) != CHANNEL_RC_OK) {
        return rc;
    }

    if ((rc = onSendClientFormatList(cliprdr)) != CHANNEL_RC_OK) {
        return rc;
    }

    return CHANNEL_RC_OK;
}

UINT RdpClipboard::onServerCapabilities(CliprdrClientContext *cliprdr, const CLIPRDR_CAPABILITIES *capabilities)
{
    if (!cliprdr || !capabilities) {
        return ERROR_INVALID_PARAMETER;
    }

    auto kclip = from(cliprdr);
    WINPR_ASSERT(kclip);

    for (UINT32 index = 0; index < capabilities->cCapabilitiesSets; index++) {
        const CLIPRDR_CAPABILITY_SET *capabilitySet = &(capabilities->capabilitySets[index]);

        if ((capabilitySet->capabilitySetType == CB_CAPSTYPE_GENERAL) && (capabilitySet->capabilitySetLength >= CB_CAPSTYPE_GENERAL_LEN)) {
            const auto *generalCapabilitySet = reinterpret_cast<const CLIPRDR_GENERAL_CAPABILITY_SET *>(capabilitySet);
            kclip->m_clipboardCapabilities = generalCapabilitySet->generalFlags;
            break;
        }
    }

    return CHANNEL_RC_OK;
}

UINT RdpClipboard::onServerFormatList(CliprdrClientContext *cliprdr, const CLIPRDR_FORMAT_LIST *formatList)
{
    if (!cliprdr || !formatList) {
        return ERROR_INVALID_PARAMETER;
    }

    auto kclip = from(cliprdr);
    WINPR_ASSERT(kclip);

    std::lock_guard lock(kclip->m_formatDataMutex);
    kclip->m_formatDataRetryDeadline = QDeadlineTimer::Forever;
    kclip->m_formatDataRetries = 0;
    qDeleteAll(kclip->m_serverFormats);
    kclip->m_serverFormats.clear();

    if (formatList->numFormats < 1) {
        return onSendClientFormatListResponse(cliprdr, true);
    }

    for (UINT32 index = 0; index < formatList->numFormats; index++) {
        CLIPRDR_FORMAT *format = new CLIPRDR_FORMAT;
        format->formatId = formatList->formats[index].formatId;
        format->formatName = nullptr;

        if (formatList->formats[index].formatName) {
            format->formatName = _strdup(formatList->formats[index].formatName);

            if (!format->formatName) {
                delete format;
                (void)onSendClientFormatListResponse(cliprdr, false);
                return CHANNEL_RC_NO_MEMORY;
            }
        }

        kclip->m_serverFormats.append(format);
    }

    UINT rc = onSendClientFormatListResponse(cliprdr, true);
    if (rc != CHANNEL_RC_OK) {
        return rc;
    }

    cliprdr_file_context_notify_new_server_format_list(kclip->m_fileContext);

    // Prefer files over text: they are rarely advertised together, and when copying files
    // the server also offers a textual rendering of the path we do not want.
    for (const auto *format : std::as_const(kclip->m_serverFormats)) {
        if (format->formatName && qstrcmp(format->formatName, "FileGroupDescriptorW") == 0) {
            return onSendClientFormatDataRequest(cliprdr, format->formatId);
        }
    }

    for (const auto *format : std::as_const(kclip->m_serverFormats)) {
        if (format->formatId == CF_UNICODETEXT) {
            return onSendClientFormatDataRequest(cliprdr, CF_UNICODETEXT);
        }
    }

    for (const auto *format : std::as_const(kclip->m_serverFormats)) {
        if (format->formatId == CF_TEXT) {
            return onSendClientFormatDataRequest(cliprdr, CF_TEXT);
        }
    }

    // No files or text advertised: request an image (or rich HTML) format.
    // Windows applications announce a subset of CF_DIBV5/CF_DIB/"PNG"/HTML
    // depending on the source, so walk the candidates.
    for (const auto *format : std::as_const(kclip->m_serverFormats)) {
        if (format->formatId == CF_DIBV5 || format->formatId == CF_DIB) {
            if ((rc = onSendClientFormatDataRequest(cliprdr, format->formatId)) != CHANNEL_RC_OK) {
                return rc;
            }
            return CHANNEL_RC_OK;
        }
    }
    for (const auto *format : std::as_const(kclip->m_serverFormats)) {
        if (format->formatName && qstrcmp(format->formatName, "PNG") == 0) {
            if ((rc = onSendClientFormatDataRequest(cliprdr, format->formatId)) != CHANNEL_RC_OK) {
                return rc;
            }
            return CHANNEL_RC_OK;
        }
    }
    for (const auto *format : std::as_const(kclip->m_serverFormats)) {
        if (format->formatName && qstrcmp(format->formatName, "HTML Format") == 0) {
            if ((rc = onSendClientFormatDataRequest(cliprdr, format->formatId)) != CHANNEL_RC_OK) {
                return rc;
            }
            return CHANNEL_RC_OK;
        }
    }

    return CHANNEL_RC_OK;
}

UINT RdpClipboard::onServerFormatListResponse(CliprdrClientContext *cliprdr, const CLIPRDR_FORMAT_LIST_RESPONSE *formatListResponse)
{
    if (!cliprdr || !formatListResponse) {
        return ERROR_INVALID_PARAMETER;
    }

    return CHANNEL_RC_OK;
}

UINT RdpClipboard::onServerFormatDataRequest(CliprdrClientContext *cliprdr, const CLIPRDR_FORMAT_DATA_REQUEST *formatDataRequest)
{
    if (!cliprdr || !formatDataRequest || !cliprdr->ClientFormatDataResponse) {
        return ERROR_INVALID_PARAMETER;
    }

    auto kclip = from(cliprdr);
    WINPR_ASSERT(kclip);

    ClipboardLocker lock(kclip->m_clipboard);
    UINT32 size = 0;
    BYTE *data = nullptr;
    if (kclip->exchangeAllowed()) {
        data = reinterpret_cast<BYTE *>(ClipboardGetData(kclip->m_clipboard, formatDataRequest->requestedFormatId, &size));
    }

    // WinPR hands back a raw FILEDESCRIPTORW array; the wire format needs a cItems prefix.
    if (data && formatDataRequest->requestedFormatId == ClipboardGetFormatId(kclip->m_clipboard, "FileGroupDescriptorW")) {
        BYTE *wireData = nullptr;
        UINT32 wireSize = 0;
        UINT error = cliprdr_serialize_file_list(reinterpret_cast<FILEDESCRIPTORW *>(data), size / sizeof(FILEDESCRIPTORW), &wireData, &wireSize);
        free(data);
        data = (error == NO_ERROR) ? wireData : nullptr;
        size = wireSize;
    }

    CLIPRDR_FORMAT_DATA_RESPONSE response = {};
    if (data) {
        response.common.msgFlags = CB_RESPONSE_OK;
        response.common.dataLen = size;
        response.requestedFormatData = data;
    } else {
        response.common.msgFlags = CB_RESPONSE_FAIL;
        response.common.dataLen = 0;
        response.requestedFormatData = nullptr;
    }

    auto rc = cliprdr->ClientFormatDataResponse(cliprdr, &response);
    free(data);
    return rc;
}

UINT RdpClipboard::onServerFormatDataResponse(CliprdrClientContext *cliprdr, const CLIPRDR_FORMAT_DATA_RESPONSE *formatDataResponse)
{
    if (!cliprdr || !formatDataResponse) {
        return ERROR_INVALID_PARAMETER;
    }

    auto kclip = from(cliprdr);
    WINPR_ASSERT(kclip);

    UINT32 requestedFormatId;
    {
        std::lock_guard lock(kclip->m_formatDataMutex);
        requestedFormatId = kclip->m_requestedFormatId;

        // Windows servers can fail a request sent right after their format
        // list and serve the same format a few milliseconds later.
        if (formatDataResponse->common.msgFlags & CB_RESPONSE_FAIL) {
            kclip->scheduleFormatDataRetry(requestedFormatId);
            return CHANNEL_RC_OK;
        }
    }

    CLIPRDR_FORMAT *format = nullptr;
    for (auto *tmpFormat : std::as_const(kclip->m_serverFormats)) {
        if (requestedFormatId == tmpFormat->formatId) {
            format = tmpFormat;
        }
    }
    if (!format) {
        return ERROR_INTERNAL_ERROR;
    }

    ClipboardLocker lock(kclip->m_clipboard);
    if (format->formatName && qstrcmp(format->formatName, "FileGroupDescriptorW") == 0) {
        if (!cliprdr_file_context_update_server_data(kclip->m_fileContext,
                                                     kclip->m_clipboard,
                                                     formatDataResponse->requestedFormatData,
                                                     formatDataResponse->common.dataLen)) {
            qCWarning(KRDC) << "File clipboard failed to update";
            return CHANNEL_RC_OK;
        }
        ClipboardSetData(kclip->m_clipboard,
                         ClipboardGetFormatId(kclip->m_clipboard, "FileGroupDescriptorW"),
                         formatDataResponse->requestedFormatData,
                         formatDataResponse->common.dataLen);
        kclip->publishReceivedFiles();
        return CHANNEL_RC_OK;
    }

    UINT32 formatId;
    if (format->formatName) {
        formatId = ClipboardRegisterFormat(kclip->m_clipboard, format->formatName);
    } else {
        formatId = format->formatId;
    }

    UINT32 size = formatDataResponse->common.dataLen;
    if (!ClipboardSetData(kclip->m_clipboard, formatId, formatDataResponse->requestedFormatData, size)) {
        return ERROR_INTERNAL_ERROR;
    }

    const BYTE *rawData = reinterpret_cast<const BYTE *>(formatDataResponse->requestedFormatData);

    if ((formatId == CF_TEXT) || (formatId == CF_UNICODETEXT)) {
        // Read the text as CF_UNICODETEXT. Since WinPR 3.32.2, the CF_TEXT it
        // converts from CF_UNICODETEXT is ASCII with \uXXXX escapes, not UTF-8.
        auto data = reinterpret_cast<char *>(ClipboardGetData(kclip->m_clipboard, CF_UNICODETEXT, &size));
        if (!data) {
            return CHANNEL_RC_OK;
        }
        QString text = QStringDecoder(QStringDecoder::Utf16LE).decode(QByteArrayView(data, size));
        free(data);
        const qsizetype end = text.indexOf(QChar::Null);
        if (end >= 0) {
            text.truncate(end);
        }
        text.replace(QLatin1String("\r\n"), QLatin1String("\n"));

        QMimeData *mimeData = new QMimeData;
        mimeData->setText(text);
        kclip->m_krdp->session->remoteClipboardChanged(mimeData);
    } else if ((formatId == CF_DIB) || (formatId == CF_DIBV5)) {
        QImage image = dibToQImage(rawData, size);
        if (!image.isNull()) {
            QMimeData *mimeData = new QMimeData;
            mimeData->setImageData(image);
            kclip->m_krdp->session->remoteClipboardChanged(mimeData);
        }
    } else if (format->formatName && qstrcmp(format->formatName, "PNG") == 0) {
        QImage image = QImage::fromData(rawData, int(size), "PNG");
        if (!image.isNull()) {
            QMimeData *mimeData = new QMimeData;
            mimeData->setImageData(image);
            kclip->m_krdp->session->remoteClipboardChanged(mimeData);
        }
    } else if (format->formatName && qstrcmp(format->formatName, "HTML Format") == 0) {
        QString html = decodeHtmlClipboardFormat(rawData, size);
        if (!html.isEmpty()) {
            QMimeData *mimeData = new QMimeData;
            mimeData->setHtml(html);
            kclip->m_krdp->session->remoteClipboardChanged(mimeData);
        }
    }

    return CHANNEL_RC_OK;
}

UINT RdpClipboard::sendFileContentsResponse(UINT32 streamId, const QByteArray &payload, bool ok)
{
    CLIPRDR_FILE_CONTENTS_RESPONSE response = {};
    response.common.msgFlags = ok ? CB_RESPONSE_OK : CB_RESPONSE_FAIL;
    response.streamId = streamId;
    response.cbRequested = ok ? UINT32(payload.size()) : 0;
    response.requestedData = ok ? reinterpret_cast<const BYTE *>(payload.constData()) : nullptr;
    return m_cliprdr->ClientFileContentsResponse(m_cliprdr, &response);
}

UINT RdpClipboard::onDelegateFileSizeSuccess(wClipboardDelegate *delegate, const wClipboardFileSizeRequest *request, UINT64 fileSize)
{
    auto kclip = reinterpret_cast<RdpClipboard *>(delegate->custom);
    QByteArray sizeLe(8, Qt::Uninitialized);
    qToLittleEndian<quint64>(fileSize, sizeLe.data());
    return kclip->sendFileContentsResponse(request->streamId, sizeLe, true);
}

UINT RdpClipboard::onDelegateFileSizeFailure(wClipboardDelegate *delegate, const wClipboardFileSizeRequest *request, UINT)
{
    auto kclip = reinterpret_cast<RdpClipboard *>(delegate->custom);
    return kclip->sendFileContentsResponse(request->streamId, {}, false);
}

UINT RdpClipboard::onDelegateFileRangeSuccess(wClipboardDelegate *delegate, const wClipboardFileRangeRequest *request, const BYTE *data, UINT32 size)
{
    auto kclip = reinterpret_cast<RdpClipboard *>(delegate->custom);
    return kclip->sendFileContentsResponse(request->streamId, QByteArray(reinterpret_cast<const char *>(data), int(size)), true);
}

UINT RdpClipboard::onDelegateFileRangeFailure(wClipboardDelegate *delegate, const wClipboardFileRangeRequest *request, UINT)
{
    auto kclip = reinterpret_cast<RdpClipboard *>(delegate->custom);
    return kclip->sendFileContentsResponse(request->streamId, {}, false);
}

UINT RdpClipboard::onServerFileContentsRequest(CliprdrClientContext *cliprdr, const CLIPRDR_FILE_CONTENTS_REQUEST *fileContentsRequest)
{
    if (!cliprdr || !fileContentsRequest || !cliprdr->ClientFileContentsResponse) {
        return ERROR_INVALID_PARAMETER;
    }

    auto kclip = from(cliprdr);
    WINPR_ASSERT(kclip);

    if (!kclip->exchangeAllowed()) {
        return kclip->sendFileContentsResponse(fileContentsRequest->streamId, {}, false);
    }

    ClipboardLocker lock(kclip->m_clipboard);
    wClipboardDelegate *delegate = ClipboardGetDelegate(kclip->m_clipboard);

    if (fileContentsRequest->dwFlags & FILECONTENTS_SIZE) {
        wClipboardFileSizeRequest request = {};
        request.streamId = fileContentsRequest->streamId;
        request.listIndex = fileContentsRequest->listIndex;
        if (delegate->ClientRequestFileSize(delegate, &request) == CHANNEL_RC_OK) {
            return CHANNEL_RC_OK;
        }
        return kclip->sendFileContentsResponse(fileContentsRequest->streamId, {}, false);
    }
    if (fileContentsRequest->dwFlags & FILECONTENTS_RANGE) {
        wClipboardFileRangeRequest request = {};
        request.streamId = fileContentsRequest->streamId;
        request.listIndex = fileContentsRequest->listIndex;
        request.nPositionLow = fileContentsRequest->nPositionLow;
        request.nPositionHigh = fileContentsRequest->nPositionHigh;
        request.cbRequested = UINT32(std::min<UINT32>(fileContentsRequest->cbRequested, UINT32(s_fileChunkSize)));
        if (delegate->ClientRequestFileRange(delegate, &request) == CHANNEL_RC_OK) {
            return CHANNEL_RC_OK;
        }
        return kclip->sendFileContentsResponse(fileContentsRequest->streamId, {}, false);
    }
    return kclip->sendFileContentsResponse(fileContentsRequest->streamId, {}, false);
}

// Called on the FUSE thread when a local application reads a file copied on the server.
UINT RdpClipboard::onClientFileContentsRequest(CliprdrClientContext *cliprdr, const CLIPRDR_FILE_CONTENTS_REQUEST *fileContentsRequest)
{
    const auto kclip = from(cliprdr);
    WINPR_ASSERT(kclip);

    // The application gets a read error
    if (!kclip->exchangeAllowed()) {
        return ERROR_ACCESS_DENIED;
    }
    return kclip->m_sendFileContentsRequest(cliprdr, fileContentsRequest);
}

void RdpClipboard::scheduleFormatDataRetry(UINT32 formatId)
{
    static constexpr int retryDelaysMs[] = {50, 150, 400, 1000};

    if (m_formatDataRetries >= int(std::size(retryDelaysMs))) {
        qCWarning(KRDC) << "Server failed to provide clipboard format" << formatId << "after" << m_formatDataRetries << "retries";
        return;
    }

    const int delay = retryDelaysMs[m_formatDataRetries++];
    m_formatDataRetryDeadline.setRemainingTime(delay, Qt::PreciseTimer);
    qCDebug(KRDC) << "Server failed to provide clipboard format" << formatId << "- retrying in" << delay << "ms";
}

void RdpClipboard::retryFormatDataRequest()
{
    std::unique_lock lock(m_formatDataMutex, std::try_to_lock);
    if (lock && m_formatDataRetryDeadline.hasExpired()) {
        m_formatDataRetryDeadline = QDeadlineTimer::Forever;
        onSendClientFormatDataRequest(m_cliprdr, m_requestedFormatId);
    }
}

void RdpClipboard::publishReceivedFiles()
{
    const char *basePath = ClipboardGetDelegate(m_clipboard)->basePath;
    if (!basePath) {
        return;
    }

    QDir dir(QString::fromUtf8(basePath));
    QList<QUrl> urls;
    const QStringList names = dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot);
    for (const QString &name : names) {
        urls << QUrl::fromLocalFile(dir.filePath(name));
    }
    if (urls.isEmpty()) {
        return;
    }

    QMimeData *mimeData = new QMimeData;
    mimeData->setUrls(urls);

    for (const char *mime : {"x-special/gnome-copied-files", "x-special/mate-copied-files"}) {
        UINT32 size = 0;
        if (auto *data = reinterpret_cast<char *>(ClipboardGetData(m_clipboard, ClipboardGetFormatId(m_clipboard, mime), &size))) {
            mimeData->setData(QString::fromUtf8(mime), QByteArray(data, int(size)));
            free(data);
        }
    }

    m_krdp->session->remoteClipboardChanged(mimeData);
}

RdpClipboard::RdpClipboard(RdpContext *krdp, CliprdrClientContext *cliprdr)
{
    m_krdp = krdp;
    m_clipboard = ClipboardCreate();

    // CF_DIBV5 is our canonical image payload. Register Qt-backed
    // synthesizers so a single stored DIBV5 also answers CF_DIB and "PNG"
    // requests regardless of how libwinpr was compiled (see comments above).
    const UINT32 pngFormat = ClipboardRegisterFormat(m_clipboard, "PNG");
    ClipboardRegisterSynthesizer(m_clipboard, CF_DIBV5, CF_DIB, synthesizeDibFromDibV5);
    if (pngFormat) {
        ClipboardRegisterSynthesizer(m_clipboard, CF_DIBV5, pngFormat, synthesizePngFromDibV5);
    }

    m_cliprdr = cliprdr;
    cliprdr->MonitorReady = onMonitorReady;
    cliprdr->ServerCapabilities = onServerCapabilities;
    cliprdr->ServerFormatList = onServerFormatList;
    cliprdr->ServerFormatListResponse = onServerFormatListResponse;
    cliprdr->ServerFormatDataRequest = onServerFormatDataRequest;
    cliprdr->ServerFormatDataResponse = onServerFormatDataResponse;
    m_sendFileContentsRequest = std::exchange(cliprdr->ClientFileContentsRequest, onClientFileContentsRequest);

    m_fileContext = cliprdr_file_context_new(this);
    cliprdr_file_context_init(m_fileContext, cliprdr);
    cliprdr->ServerFileContentsRequest = onServerFileContentsRequest;

    wClipboardDelegate *delegate = ClipboardGetDelegate(m_clipboard);
    delegate->custom = this;
    delegate->ClipboardFileSizeSuccess = onDelegateFileSizeSuccess;
    delegate->ClipboardFileSizeFailure = onDelegateFileSizeFailure;
    delegate->ClipboardFileRangeSuccess = onDelegateFileRangeSuccess;
    delegate->ClipboardFileRangeFailure = onDelegateFileRangeFailure;
}

RdpClipboard::~RdpClipboard()
{
    qDeleteAll(m_serverFormats);
    m_serverFormats.clear();

    cliprdr_file_context_uninit(m_fileContext, m_cliprdr);
    cliprdr_file_context_free(m_fileContext);

    m_cliprdr->ClientFileContentsRequest = m_sendFileContentsRequest;
    m_cliprdr->custom = nullptr;
    m_cliprdr = nullptr;
    ClipboardDestroy(m_clipboard);
    m_krdp->clipboard = nullptr;
}

bool RdpClipboard::sendClipboard(const QMimeData *data)
{
    // TODO: add support for other formats like hasImage(), hasHtml()

    if (data->hasUrls()) {
        bool haveLocalFiles = false;
        QByteArray uriList;
        const QList<QUrl> urls = data->urls();
        for (const QUrl &url : urls) {
            if (!url.isLocalFile() || !QFileInfo::exists(url.toLocalFile())) {
                continue;
            }
            haveLocalFiles = true;
            uriList += url.toString(QUrl::FullyEncoded).toUtf8() + "\r\n";
        }

        if (haveLocalFiles) {
            ClipboardLocker lock(m_clipboard);
            ClipboardSetData(m_clipboard, ClipboardGetFormatId(m_clipboard, "text/uri-list"), uriList.constData(), UINT32(uriList.size()));
            onSendClientFormatList(m_cliprdr);
            return true;
        }
    }

    if (data->hasText()) {
        const QString text = data->text();

        ClipboardLocker lock(m_clipboard);
        if (text.isEmpty()) {
            ClipboardEmpty(m_clipboard);
        } else {
            // CF_TEXT is ANSI text in the code page given by CF_LOCALE, not UTF-8.
            // Store the text as CF_UNICODETEXT instead: UTF-16LE with CRLF line
            // endings and a terminating NUL.
            QString unicodeText = text;
            unicodeText.replace(QLatin1String("\r\n"), QLatin1String("\n"));
            unicodeText.replace(QLatin1Char('\n'), QLatin1String("\r\n"));
            QByteArray bytes((unicodeText.size() + 1) * qsizetype(sizeof(quint16)), Qt::Uninitialized);
            qToLittleEndian<quint16>(unicodeText.utf16(), unicodeText.size() + 1, bytes.data());
            if (!ClipboardSetData(m_clipboard, CF_UNICODETEXT, bytes.constData(), UINT32(bytes.size()))) {
                qCWarning(KRDC) << "Failed to store clipboard text";
            }
        }

        onSendClientFormatList(m_cliprdr);
        return true;
    }

    // Pure-HTML copies (no plain-text rendition) go out as CF_HTML. The
    // clipboard only holds one payload, so text above wins when both exist.
    if (data->hasHtml()) {
        QByteArray cfHtml = encodeHtmlClipboardFormat(data->html());
        ClipboardLocker lock(m_clipboard);
        UINT32 htmlFormat = ClipboardGetFormatId(m_clipboard, "HTML Format");
        if (!cfHtml.isEmpty() && htmlFormat && ClipboardSetData(m_clipboard, htmlFormat, cfHtml.constData(), UINT32(cfHtml.size()))) {
            onSendClientFormatList(m_cliprdr);
            return true;
        }
    }

    // Images (e.g. screenshots) go out as CF_DIBV5; CF_DIB and "PNG"
    // requests are answered by the synthesizers registered in the ctor.
    if (data->hasImage()) {
        const QImage image = qvariant_cast<QImage>(data->imageData());
        if (!image.isNull()) {
            QByteArray dibV5 = qImageToDibV5(image);
            ClipboardLocker lock(m_clipboard);
            if (!dibV5.isEmpty() && ClipboardSetData(m_clipboard, CF_DIBV5, dibV5.constData(), UINT32(dibV5.size()))) {
                onSendClientFormatList(m_cliprdr);
                return true;
            }
        }
    }

    return false;
}
