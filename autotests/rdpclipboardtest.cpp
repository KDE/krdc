/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "fakerdpserver.h"
#include "hostsettings.h"
#include "remoteviewfactory.h"

#include <KConfig>
#include <KConfigGroup>
#include <KPluginFactory>
#include <KPluginMetaData>

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QFile>
#include <QImage>
#include <QMimeData>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>
#include <QUrl>
#include <QtEndian>

#include <winpr/clipboard.h>
#include <winpr/version.h>

#include <algorithm>
#include <chrono>
#include <memory>

// Only reached when something is broken, so long enough for a busy machine
static constexpr std::chrono::seconds Timeout{30};

static bool hasFormatId(const QList<FakeRdpServer::ClipboardFormat> &formats, quint32 id)
{
    return std::ranges::any_of(formats, [id](const auto &format) {
        return format.id == id;
    });
}

static std::optional<quint32> findFormatByName(const QList<FakeRdpServer::ClipboardFormat> &formats, const QString &name)
{
    const auto it = std::ranges::find_if(formats, [&name](const auto &format) {
        return format.name == name;
    });
    return it == formats.end() ? std::nullopt : std::optional<quint32>(it->id);
}

static QByteArray utf16LeBytes(std::u16string_view units)
{
    QByteArray bytes(qsizetype(units.size() * sizeof(quint16)), Qt::Uninitialized);
    for (size_t i = 0; i < units.size(); ++i) {
        qToLittleEndian<quint16>(units[i], bytes.data() + qsizetype(i * sizeof(quint16)));
    }
    return bytes;
}

static QByteArray buildTestDib32(const QImage &image)
{
    // 40-byte BITMAPINFOHEADER + bottom-up 32bpp BGRA pixel data ([MS-WMF] 2.2.2.3)
    const qint32 width = image.width();
    const qint32 height = image.height();
    const quint32 imageSize = quint32(width * height * 4);
    QByteArray dib(40 + qsizetype(imageSize), '\0');

    qToLittleEndian<quint32>(40, dib.data() + 0); // biSize
    qToLittleEndian<qint32>(width, dib.data() + 4); // biWidth
    qToLittleEndian<qint32>(height, dib.data() + 8); // biHeight (positive = bottom-up)
    qToLittleEndian<quint16>(1, dib.data() + 12); // biPlanes
    qToLittleEndian<quint16>(32, dib.data() + 14); // biBitCount
    qToLittleEndian<quint32>(0, dib.data() + 16); // biCompression = BI_RGB
    qToLittleEndian<quint32>(imageSize, dib.data() + 20); // biSizeImage

    char *dst = dib.data() + 40;
    for (int y = height - 1; y >= 0; --y) {
        for (int x = 0; x < width; ++x) {
            const QRgb pixel = image.pixel(x, y);
            *dst++ = char(qBlue(pixel));
            *dst++ = char(qGreen(pixel));
            *dst++ = char(qRed(pixel));
            *dst++ = char(0xFF);
        }
    }
    return dib;
}

static QByteArray withoutImageSize(QByteArray dib)
{
    qToLittleEndian<quint32>(0, dib.data() + 20); // biSizeImage
    return dib;
}

// 8 bits per pixel, with only the colors in use in the table (biClrUsed)
static QByteArray buildPaletteDib(const QImage &image)
{
    const QImage indexed = image.convertToFormat(QImage::Format_Indexed8);
    QByteArray dib = buildTestDib32(image).first(40);
    qToLittleEndian<quint16>(8, dib.data() + 14); // biBitCount
    qToLittleEndian<quint32>(quint32(indexed.sizeInBytes()), dib.data() + 20); // biSizeImage
    qToLittleEndian<quint32>(quint32(indexed.colorCount()), dib.data() + 32); // biClrUsed
    const QList<QRgb> colors = indexed.colorTable();
    for (const QRgb color : colors) {
        dib.append(char(qBlue(color))).append(char(qGreen(color))).append(char(qRed(color))).append('\0');
    }
    for (int y = indexed.height() - 1; y >= 0; --y) {
        dib.append(reinterpret_cast<const char *>(indexed.constScanLine(y)), indexed.bytesPerLine());
    }
    return dib;
}

static QByteArray withColorMasks(QByteArray dib)
{
    // BI_BITFIELDS puts red, green and blue masks between a 40-byte header and the pixels ([MS-WMF] 2.2.2.9)
    qToLittleEndian<quint32>(3, dib.data() + 16); // biCompression = BI_BITFIELDS
    QByteArray masks(12, '\0');
    qToLittleEndian<quint32>(0x00FF0000, masks.data() + 0);
    qToLittleEndian<quint32>(0x0000FF00, masks.data() + 4);
    qToLittleEndian<quint32>(0x000000FF, masks.data() + 8);
    return dib.insert(40, masks);
}

class RdpClipboardTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void clientTextOmitsAnsiAndEncodesUtf16CrLf();
    void clientEmptyClipboardOmitsCfRaw();
    void clientPureHtmlEncodesCfHtmlByteOffsets();
    void clientImageEncodesOpaqueDibV5AndSynthesizers();
    void serverTextPriorityCrLfAndNulTruncation();
    void serverHtmlFragmentDecoding();
    void serverImageDecoding_data();
    void serverImageDecoding();
    void serverTransientFormatDataFailureRetries();
    void blockedExchange_data();
    void blockedExchange();
    void cleanup();

private:
    bool connectToServer();
    std::optional<FakeRdpServer::ClipboardDataResponse> requestFromClient(quint32 formatId);

    RemoteViewFactory *m_factory = nullptr;
    KConfig m_config{QString(), KConfig::SimpleConfig};
    std::unique_ptr<FakeRdpServer> m_server;
    std::unique_ptr<RemoteConnection> m_connection;
};

void RdpClipboardTest::initTestCase()
{
    const auto result = KPluginFactory::instantiatePlugin<RemoteViewFactory>(KPluginMetaData(QStringLiteral(RDP_PLUGIN_FILE)), this);
    QVERIFY2(result, qPrintable(result.errorText));
    m_factory = result.plugin;
}

void RdpClipboardTest::cleanup()
{
    if (m_connection) {
        m_connection->startQuitting();
    }
    m_server.reset();
    QThreadPool::globalInstance()->waitForDone();
    m_connection.reset();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QApplication::clipboard()->clear();
}

bool RdpClipboardTest::connectToServer()
{
    KConfigGroup group = m_config.group(QStringLiteral("host"));
    group.writeEntry("resolution", 0); // Fixed size, whatever the screen
    group.writeEntry("sound", 2); // Disabled
    group.writeEntry("securityNLA", false);
    group.writeEntry("clipboardSharing", true);

    m_server = std::make_unique<FakeRdpServer>();
    m_server->enableClipboard = true;

    const QUrl url(QStringLiteral("rdp://user:password@localhost:%1").arg(m_server->serverPort()));
    m_connection.reset(m_factory->createConnection(url, group));
    const QSignalSpy disconnected(m_connection.get(), &RemoteConnection::disconnected);
    const auto ready = [this, &disconnected] {
        return (m_connection->status() == RemoteConnection::Connected && m_server->clipboardReady && !m_server->clientFormatLists.isEmpty())
            || !disconnected.isEmpty();
    };
    return m_connection->start() && QTest::qWaitFor(ready, Timeout) && disconnected.isEmpty();
}

std::optional<FakeRdpServer::ClipboardDataResponse> RdpClipboardTest::requestFromClient(quint32 formatId)
{
    const qsizetype before = m_server->clientDataResponses.size();
    if (!m_server->requestClientClipboardData(formatId)) {
        return std::nullopt;
    }
    const auto received = [this, before] {
        return m_server->clientDataResponses.size() > before;
    };
    if (!QTest::qWaitFor(received, Timeout)) {
        return std::nullopt;
    }
    return m_server->clientDataResponses.last();
}

// Omitting CF_TEXT/CF_OEMTEXT/CF_LOCALE avoids WinPR's \uXXXX ASCII escaping on Windows servers.
void RdpClipboardTest::clientTextOmitsAnsiAndEncodesUtf16CrLf()
{
    QVERIFY(connectToServer());

    const qsizetype before = m_server->clientFormatLists.size();
    QApplication::clipboard()->setText(QStringLiteral("hello\nworld"));
    QVERIFY(QTest::qWaitFor(
        [this, before] {
            return m_server->clientFormatLists.size() > before;
        },
        Timeout));

    const auto &formats = m_server->clientFormatLists.last();
    QVERIFY(hasFormatId(formats, CF_UNICODETEXT));
    QVERIFY(!hasFormatId(formats, CF_TEXT));
    QVERIFY(!hasFormatId(formats, CF_OEMTEXT));
    QVERIFY(!hasFormatId(formats, CF_LOCALE));

    const auto response = requestFromClient(CF_UNICODETEXT);
    if (!response) {
        QFAIL("No clipboard response for CF_UNICODETEXT");
    }
    QVERIFY(response->ok);
    QCOMPARE(response->data, utf16LeBytes(std::u16string_view(u"hello\r\nworld\0", 13)));
}

// WinPR reports internal CF_RAW when empty; the protocol expects an empty format list.
void RdpClipboardTest::clientEmptyClipboardOmitsCfRaw()
{
    QVERIFY(connectToServer());
    QVERIFY(m_server->clientFormatLists.first().isEmpty());
}

void RdpClipboardTest::clientPureHtmlEncodesCfHtmlByteOffsets()
{
    QVERIFY(connectToServer());

    // Multi-byte UTF-8 characters catch character-count vs byte-offset mistakes
    const QString html = QStringLiteral("<p>Hello <b>世界</b></p>");
    const qsizetype before = m_server->clientFormatLists.size();
    auto *mime = new QMimeData;
    mime->setHtml(html);
    QApplication::clipboard()->setMimeData(mime);
    QVERIFY(QTest::qWaitFor(
        [this, before] {
            return m_server->clientFormatLists.size() > before;
        },
        Timeout));

    const auto htmlFormatId = findFormatByName(m_server->clientFormatLists.last(), QStringLiteral("HTML Format"));
    if (!htmlFormatId) {
        QFAIL("HTML Format was not announced");
    }

    const auto response = requestFromClient(*htmlFormatId);
    if (!response) {
        QFAIL("No clipboard response for HTML Format");
    }
    QVERIFY(response->ok);

    const QByteArray &cfHtml = response->data;
    QVERIFY(cfHtml.startsWith("Version:0.9\n"));

    auto headerOffset = [&cfHtml](const QByteArray &key) -> int {
        const QList<QByteArray> lines = cfHtml.split('\n');
        const auto it = std::ranges::find_if(lines, [&key](const QByteArray &line) {
            return line.startsWith(key);
        });
        if (it == lines.end()) {
            return -1;
        }
        bool ok = false;
        const int value = it->mid(key.size()).trimmed().toInt(&ok);
        return ok ? value : -1;
    };

    const int startHtml = headerOffset("StartHTML:");
    const int endHtml = headerOffset("EndHTML:");
    const int startFragment = headerOffset("StartFragment:");
    const int endFragment = headerOffset("EndFragment:");

    QVERIFY(startHtml > 0);
    QCOMPARE(endHtml, cfHtml.size());
    QVERIFY(startHtml < startFragment);
    QVERIFY(startFragment < endFragment);
    QVERIFY(endFragment < endHtml);

    const QByteArray htmlSlice = cfHtml.mid(startHtml, endHtml - startHtml);
    QVERIFY(htmlSlice.startsWith("<html>"));
    QVERIFY(htmlSlice.endsWith("</html>"));
    QCOMPARE(cfHtml.mid(startFragment, endFragment - startFragment), html.toUtf8());
}

void RdpClipboardTest::clientImageEncodesOpaqueDibV5AndSynthesizers()
{
    QVERIFY(connectToServer());

    QImage image(4, 3, QImage::Format_RGB32);
    image.fill(qRgb(0x20, 0x40, 0x60));
    image.setPixel(0, 0, qRgb(0x11, 0x22, 0x33));
    image.setPixel(3, 0, qRgb(0x44, 0x55, 0x66));
    image.setPixel(0, 2, qRgb(0x77, 0x88, 0x99));
    image.setPixel(3, 2, qRgb(0xAA, 0xBB, 0xCC));
    // Zero alpha bytes to verify opaque 0xFF alpha normalization in DIB/DIBV5 output
    for (int y = 0; y < image.height(); ++y) {
        uchar *line = image.scanLine(y);
        for (int x = 0; x < image.width(); ++x) {
            line[x * 4 + 3] = 0x00;
        }
    }

    const qsizetype before = m_server->clientFormatLists.size();
    auto *mime = new QMimeData;
    mime->setImageData(image);
    QApplication::clipboard()->setMimeData(mime);
    QVERIFY(QTest::qWaitFor(
        [this, before] {
            return m_server->clientFormatLists.size() > before;
        },
        Timeout));

    const auto &formats = m_server->clientFormatLists.last();
    QVERIFY(hasFormatId(formats, CF_DIBV5));
    QVERIFY(hasFormatId(formats, CF_DIB));

    // CF_DIBV5: 124-byte BITMAPV5HEADER + 4*3*4 bottom-up BGRA pixels with opaque 0xFF alpha
    const auto dibV5 = requestFromClient(CF_DIBV5);
    if (!dibV5) {
        QFAIL("No clipboard response for CF_DIBV5");
    }
    QVERIFY(dibV5->ok);
    const QByteArray &v5Data = dibV5->data;
    QCOMPARE(v5Data.size(), 124 + 4 * 3 * 4);
    QCOMPARE(qFromLittleEndian<quint32>(v5Data.constData() + 0), 124u);
    QCOMPARE(qFromLittleEndian<qint32>(v5Data.constData() + 4), 4);
    QCOMPARE(qFromLittleEndian<qint32>(v5Data.constData() + 8), 3);
    QCOMPARE(qFromLittleEndian<quint16>(v5Data.constData() + 12), quint16(1));
    QCOMPARE(qFromLittleEndian<quint16>(v5Data.constData() + 14), quint16(32));
    QCOMPARE(qFromLittleEndian<quint32>(v5Data.constData() + 16), 0u);
    QCOMPARE(qFromLittleEndian<quint32>(v5Data.constData() + 20), 48u);

    const auto *v5Pixels = reinterpret_cast<const uchar *>(v5Data.constData() + 124);
    for (int i = 0; i < 4 * 3; ++i) {
        QCOMPARE(v5Pixels[i * 4 + 3], uchar(0xFF));
    }
    // Bottom-up: row 0 in DIB is y=2 in QImage, row 2 is y=0
    QCOMPARE(QByteArrayView(v5Data.constData() + 124, 4), QByteArrayView("\x99\x88\x77\xFF", 4));
    QCOMPARE(QByteArrayView(v5Data.constData() + 124 + (2 * 4 + 3) * 4, 4), QByteArrayView("\x66\x55\x44\xFF", 4));

    // Requesting "PNG" is omitted here: on WinPR >= 3.32.2, ClipboardRegisterSynthesizer leaves the
    // appended synthesizer's pfnSynthesizeEx slot uninitialized, so ClipboardGetData("PNG") SIGSEGVs.

    // Synthesized CF_DIB: 40-byte BITMAPINFOHEADER + 4*3*4 bottom-up BGRA pixels
    const auto dib = requestFromClient(CF_DIB);
    if (!dib) {
        QFAIL("No clipboard response for CF_DIB");
    }
#if WINPR_VERSION_MAJOR > 3 || (WINPR_VERSION_MAJOR == 3 && (WINPR_VERSION_MINOR > 32 || (WINPR_VERSION_MINOR == 32 && WINPR_VERSION_REVISION >= 2)))
    QEXPECT_FAIL("", "WinPR >= 3.32.2 appends instead of overwriting its built-in CF_DIBV5->CF_DIB synthesizer, which fails", Abort);
#endif
    QVERIFY(dib->ok);
    const QByteArray &dibData = dib->data;
    QCOMPARE(dibData.size(), 40 + 4 * 3 * 4);
    QCOMPARE(qFromLittleEndian<quint32>(dibData.constData() + 0), 40u);
    QCOMPARE(qFromLittleEndian<qint32>(dibData.constData() + 4), 4);
    QCOMPARE(qFromLittleEndian<qint32>(dibData.constData() + 8), 3);
    QCOMPARE(qFromLittleEndian<quint16>(dibData.constData() + 14), quint16(32));
    QCOMPARE(QByteArrayView(dibData.constData() + 40, 4), QByteArrayView("\x99\x88\x77\xFF", 4));
    QCOMPARE(QByteArrayView(dibData.constData() + 40 + (2 * 4 + 3) * 4, 4), QByteArrayView("\x66\x55\x44\xFF", 4));
}

void RdpClipboardTest::serverTextPriorityCrLfAndNulTruncation()
{
    QVERIFY(connectToServer());

    m_server->onClientFormatDataRequest = [](quint32 formatId) -> std::optional<QByteArray> {
        if (formatId == CF_UNICODETEXT) {
            return utf16LeBytes(std::u16string_view(u"a\r\nb\0trailing\0", 14));
        }
        return std::nullopt;
    };

    // Put CF_TEXT first so only explicit priority picks CF_UNICODETEXT
    QVERIFY(m_server->sendServerFormatList({{CF_TEXT, {}}, {CF_UNICODETEXT, {}}}));

    QVERIFY(QTest::qWaitFor(
        [] {
            return QApplication::clipboard()->text() == QStringLiteral("a\nb");
        },
        Timeout));
    QCOMPARE(m_server->clientDataRequests, QList<quint32>{CF_UNICODETEXT});
}

void RdpClipboardTest::serverHtmlFragmentDecoding()
{
    QVERIFY(connectToServer());

    constexpr quint32 htmlFormatId = 0xC100;
    const QByteArray cfHtml =
        "Version:0.9\r\n"
        "StartHTML:0000000189\r\n"
        "EndHTML:0000000280\r\n"
        "StartFragment:0000000225\r\n"
        "EndFragment:0000000244\r\n"
        "StartSelection:0000000225\r\n"
        "EndSelection:0000000244\r\n"
        "SourceURL:https://example.com/\r\n"
        "<html>\r\n"
        "<body>\r\n"
        "<!--StartFragment--><b>Hello 世界</b><!--EndFragment-->\r\n"
        "</body>\r\n"
        "</html>";

    m_server->onClientFormatDataRequest = [cfHtml](quint32 formatId) -> std::optional<QByteArray> {
        if (formatId == htmlFormatId) {
            return cfHtml;
        }
        return std::nullopt;
    };

    QVERIFY(m_server->sendServerFormatList({{htmlFormatId, QStringLiteral("HTML Format")}}));

    QVERIFY(QTest::qWaitFor(
        [] {
            const QMimeData *mime = QApplication::clipboard()->mimeData();
            return mime && mime->hasHtml() && mime->html() == QStringLiteral("<b>Hello 世界</b>");
        },
        Timeout));
    QCOMPARE(m_server->clientDataRequests, QList<quint32>{htmlFormatId});
}

void RdpClipboardTest::serverImageDecoding_data()
{
    QTest::addColumn<quint32>("formatId");
    QTest::addColumn<QString>("formatName");
    QTest::addColumn<QByteArray>("payload");

    // Large enough that reading from a wrong offset stays within the data
    QImage expected(64, 64, QImage::Format_RGB32);
    expected.fill(qRgb(0x12, 0x34, 0x56));
    expected.setPixel(63, 0, qRgb(0x65, 0x43, 0x21));
    expected.setPixel(0, 63, qRgb(0xFE, 0xDC, 0xBA));
    expected.setPixel(63, 63, qRgb(0xAB, 0xCD, 0xEF));

    QByteArray png;
    QBuffer buffer(&png);
    QVERIFY(buffer.open(QIODevice::WriteOnly));
    QVERIFY(expected.save(&buffer, "PNG"));

    QTest::newRow("CF_DIB") << quint32(CF_DIB) << QString() << buildTestDib32(expected);
    QTest::newRow("CF_DIB with color masks") << quint32(CF_DIB) << QString() << withColorMasks(buildTestDib32(expected));
    QTest::newRow("CF_DIB with color masks, without image size") << quint32(CF_DIB) << QString() << withColorMasks(withoutImageSize(buildTestDib32(expected)));
    QTest::newRow("CF_DIB with a short color table") << quint32(CF_DIB) << QString() << buildPaletteDib(expected);
    QTest::newRow("PNG") << quint32(0xC101) << QStringLiteral("PNG") << png;
}

void RdpClipboardTest::serverImageDecoding()
{
    QFETCH(quint32, formatId);
    QFETCH(QString, formatName);
    QFETCH(QByteArray, payload);

    QVERIFY(connectToServer());

    m_server->onClientFormatDataRequest = [formatId, payload](quint32 requestedId) -> std::optional<QByteArray> {
        if (requestedId == formatId) {
            return payload;
        }
        return std::nullopt;
    };

    QVERIFY(m_server->sendServerFormatList({{formatId, formatName}}));

    QVERIFY(QTest::qWaitFor(
        [] {
            return !QApplication::clipboard()->image().isNull();
        },
        Timeout));

    const QImage actual = QApplication::clipboard()->image();
    QCOMPARE(actual.size(), QSize(64, 64));
    QCOMPARE(actual.pixel(0, 0), qRgb(0x12, 0x34, 0x56));
    QCOMPARE(actual.pixel(63, 0), qRgb(0x65, 0x43, 0x21));
    QCOMPARE(actual.pixel(0, 63), qRgb(0xFE, 0xDC, 0xBA));
    QCOMPARE(actual.pixel(63, 63), qRgb(0xAB, 0xCD, 0xEF));
    QCOMPARE(m_server->clientDataRequests, QList<quint32>{formatId});
}

void RdpClipboardTest::serverTransientFormatDataFailureRetries()
{
    QVERIFY(connectToServer());

    m_server->onClientFormatDataRequest = [attempts = 0](quint32 formatId) mutable -> std::optional<QByteArray> {
        if (formatId != CF_UNICODETEXT) {
            return std::nullopt;
        }
        if (attempts++ == 0) {
            return std::nullopt; // First attempt fails with CB_RESPONSE_FAIL
        }
        return utf16LeBytes(std::u16string_view(u"retried\0", 8));
    };

    QVERIFY(m_server->sendServerFormatList({{CF_UNICODETEXT, {}}}));

    QVERIFY(QTest::qWaitFor(
        [] {
            return QApplication::clipboard()->text() == QStringLiteral("retried");
        },
        Timeout));
    QCOMPARE(m_server->clientDataRequests, (QList<quint32>{CF_UNICODETEXT, CF_UNICODETEXT}));
}

void RdpClipboardTest::blockedExchange_data()
{
    QTest::addColumn<bool>("clipboardSharing");
    QTest::addColumn<bool>("viewOnly");
    QTest::newRow("sharing off") << false << false;
    QTest::newRow("view only") << true << true;
}

void RdpClipboardTest::blockedExchange()
{
    QFETCH(bool, clipboardSharing);
    QFETCH(bool, viewOnly);

    QVERIFY(connectToServer());
    const auto setBlocked = [&](bool blocked) {
        m_connection->hostSettings()->setClipboardSharing(!blocked || clipboardSharing);
        m_connection->updateConfiguration();
        m_connection->setViewOnly(blocked && viewOnly);
    };

    const qsizetype before = m_server->clientFormatLists.size();
    QApplication::clipboard()->setText(QStringLiteral("announced"));
    QVERIFY(QTest::qWaitFor(
        [this, before] {
            return m_server->clientFormatLists.size() > before;
        },
        Timeout));

    setBlocked(true);
    QVERIFY(m_server->sendServerFormatList({{CF_UNICODETEXT, {}}}));
    const auto refused = requestFromClient(CF_UNICODETEXT);
    QVERIFY(refused && !refused->ok);
    // The client handles the format list first, so it would have sent a request before the refusal
    QCOMPARE(m_server->clientDataRequests, QList<quint32>{});

    setBlocked(false);
    const auto answered = requestFromClient(CF_UNICODETEXT);
    QVERIFY(answered && answered->ok);
}

int main(int argc, char *argv[])
{
    // FreeRDP finds the user's files without QStandardPaths, so test mode is not enough
    QTemporaryDir home;
    for (const char *variable : {"HOME", "XDG_CONFIG_HOME", "XDG_CONFIG_DIRS", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR"}) {
        qputenv(variable, QFile::encodeName(home.path()));
    }
    qputenv("DBUS_SESSION_BUS_ADDRESS", "disabled:");
    qputenv("no_proxy", "*");
    qputenv("QT_QPA_PLATFORM", "offscreen");

    QApplication app(argc, argv);
    RdpClipboardTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "rdpclipboardtest.moc"
