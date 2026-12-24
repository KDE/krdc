/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "vncclientthread.h"
#include "krdc_debug.h"

#include <QDeadlineTimer>
#include <QUrl>
#include <QtEndian>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <sys/types.h>
#include <thread>
#include <unistd.h>

// for detecting intel AMT KVM vnc server
static constexpr QLatin1StringView INTEL_AMT_KVM_STRING{"Intel(r) AMT KVM"};
// Collapse complex dirty regions to their bounding rect to bound region and copy overhead.
static constexpr int MAX_DIRTY_RECTS = 64;

struct VncClientThread::DnsLookup {
    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    bool canceled = false;
    int result = 0;
    addrinfo *addresses = nullptr;
};

// Dispatch from this static callback context to the member context.
rfbBool VncClientThread::newclientStatic(rfbClient *cl)
{
    VncClientThread *t = static_cast<VncClientThread *>(rfbClientGetClientData(cl, nullptr));
    Q_ASSERT(t);

    return t->newclient();
}

// Dispatch from this static callback context to the member context.
void VncClientThread::updatefbStaticPartial(rfbClient *cl, int x, int y, int w, int h)
{
    VncClientThread *t = static_cast<VncClientThread *>(rfbClientGetClientData(cl, nullptr));
    Q_ASSERT(t);

    t->updatefbPartial(x, y, w, h);
}

// Dispatch from this static callback context to the member context.
void VncClientThread::updateFbStaticFinished(rfbClient *cl)
{
    VncClientThread *t = static_cast<VncClientThread *>(rfbClientGetClientData(cl, nullptr));
    Q_ASSERT(t);

    t->updatefbFinished();
}

// Dispatch from this static callback context to the member context.
void VncClientThread::cuttextStatic(rfbClient *cl, const char *text, int textlen)
{
    VncClientThread *t = static_cast<VncClientThread *>(rfbClientGetClientData(cl, nullptr));
    Q_ASSERT(t);

    t->cuttext(text, textlen, false);
}

// Dispatch from this static callback context to the member context.
void VncClientThread::cuttextUtf8Static(rfbClient *cl, const char *text, int textlen)
{
    VncClientThread *t = static_cast<VncClientThread *>(rfbClientGetClientData(cl, nullptr));
    Q_ASSERT(t);

    t->cuttext(text, textlen, true);
}

// Dispatch from this static callback context to the member context.
char *VncClientThread::passwdHandlerStatic(rfbClient *cl)
{
    VncClientThread *t = static_cast<VncClientThread *>(rfbClientGetClientData(cl, nullptr));
    Q_ASSERT(t);

    return t->passwdHandler();
}

// Dispatch from this static callback context to the member context.
rfbCredential *VncClientThread::credentialHandlerStatic(rfbClient *cl, int credentialType)
{
    VncClientThread *t = static_cast<VncClientThread *>(rfbClientGetClientData(cl, nullptr));
    Q_ASSERT(t);

    return t->credentialHandler(credentialType);
}

// Dispatch from this static callback context to the member context.
void VncClientThread::outputHandlerStatic(const char *format, ...)
{
    VncClientThread *t = qobject_cast<VncClientThread *>(QThread::currentThread());
    if (!t) {
        return;
    }

    va_list args;
    va_start(args, format);
    t->outputHandler(format, args);
    va_end(args);
}

void VncClientThread::cursorShapeHandlerStatic(rfbClient *cl, int xhot, int yhot, int width, int height, int bpp)
{
    VncClientThread *t = static_cast<VncClientThread *>(rfbClientGetClientData(cl, nullptr));
    Q_ASSERT(t);

    if (width <= 0 || height <= 0 || !cl->rcSource || !cl->rcMask) {
        return;
    }

    if (bpp != 4) {
        qCWarning(KRDC) << "Unsupported bpp value for cursor shape:" << bpp;
        return;
    }

    // Build an owning ARGB32 image so QPixmap/QCursor are constructed only on the GUI thread.
    QImage argb = QImage(cl->rcSource, width, height, QImage::Format_RGB32).convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < height; ++y) {
        QRgb *line = reinterpret_cast<QRgb *>(argb.scanLine(y));
        const uint8_t *maskLine = cl->rcMask + static_cast<std::size_t>(y) * width;
        for (int x = 0; x < width; ++x) {
            if (maskLine[x] == 0) {
                line[x] = 0;
            }
        }
    }

    Q_EMIT t->gotCursor(argb, QPoint(xhot, yhot));
}

rfbBool VncClientThread::cursorPositionHandlerStatic(rfbClient *cl, int x, int y)
{
    VncClientThread *t = static_cast<VncClientThread *>(rfbClientGetClientData(cl, nullptr));
    Q_ASSERT(t);

    Q_EMIT t->cursorMoved(QPoint(x, y));
    return true;
}

void VncClientThread::setClientColorDepth(rfbClient *cl, VncClientThread::ColorDepth cd)
{
    switch (cd) {
    case bpp8:
        if (m_colorTable.isEmpty()) {
            m_colorTable.resize(256);
            for (int i = 0; i < 256; ++i) {
                // Scale the 3-bit red, 3-bit green and 2-bit blue fields to the full 0-255 range.
                const int r = (i & 0x07) * 255 / 7;
                const int g = ((i >> 3) & 0x07) * 255 / 7;
                const int b = ((i >> 6) & 0x03) * 255 / 3;
                m_colorTable[i] = qRgb(r, g, b);
            }
        }
        cl->format.depth = 8;
        cl->format.bitsPerPixel = 8;
        cl->format.redShift = 0;
        cl->format.greenShift = 3;
        cl->format.blueShift = 6;
        cl->format.redMax = 7;
        cl->format.greenMax = 7;
        cl->format.blueMax = 3;
        break;
    case bpp16:
        cl->format.depth = 16;
        cl->format.bitsPerPixel = 16;
        cl->format.redShift = 11;
        cl->format.greenShift = 5;
        cl->format.blueShift = 0;
        cl->format.redMax = 0x1f;
        cl->format.greenMax = 0x3f;
        cl->format.blueMax = 0x1f;
        break;
    case bpp32:
    default:
        cl->format.depth = 24;
        cl->format.bitsPerPixel = 32;
        cl->format.redShift = 16;
        cl->format.greenShift = 8;
        cl->format.blueShift = 0;
        cl->format.redMax = 0xff;
        cl->format.greenMax = 0xff;
        cl->format.blueMax = 0xff;
    }
}

static void applyQualityToClient(rfbClient *cl, const VncQualitySettings &settings, bool is8Bit)
{
    if (is8Bit) {
        // bpp8 and tight encoding is not supported in libvncclient
        cl->appData.encodingsString = "copyrect zrle ultra zlib hextile corre rre raw";
    } else if (settings.enableJpeg) {
        cl->appData.encodingsString = "copyrect tight zrle ultra zlib hextile corre rre raw";
    } else {
        cl->appData.encodingsString = "copyrect tight zrle zlib hextile raw";
    }
    cl->appData.compressLevel = qBound(vncMinQualityLevel, settings.compressLevel, vncMaxQualityLevel);
    cl->appData.qualityLevel = qBound(vncMinQualityLevel, settings.jpegQuality, vncMaxQualityLevel);
    cl->appData.enableJPEG = !is8Bit && settings.enableJpeg;
}

// QEMU sends too little data for a cursor shape in other formats, and the rest of the session is misread
static bool canUseCursorShapes(const rfbClient *cl)
{
    return cl->format.bitsPerPixel == 32;
}

rfbBool VncClientThread::newclient()
{
    // 8bit color hack for Intel(r) AMT KVM "classic vnc" = vnc server built in in Intel Vpro chipsets.
    if (INTEL_AMT_KVM_STRING == QLatin1String(cl->desktopName)) {
        qCDebug(KRDC) << "Intel(R) AMT KVM: switching to 8 bit color depth (workaround, recent libvncserver needed)";
        setColorDepth(bpp8);
    }
    setClientColorDepth(cl, colorDepth());

    const int width = cl->width, height = cl->height, depth = cl->format.bitsPerPixel;
    const std::uint64_t size = static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) * static_cast<std::uint64_t>(depth / 8);
    if (width <= 0 || height <= 0 || depth <= 0 || size == 0 || size > static_cast<std::uint64_t>(std::numeric_limits<int>::max())) {
        return false;
    }
    m_frameBuffer = std::make_unique<uint8_t[]>(size);
    cl->frameBuffer = m_frameBuffer.get();
    memset(cl->frameBuffer, '\0', static_cast<std::size_t>(size));
    m_frameReallocated = true;
    m_frameDirtyRegion = QRegion();

    VncQualitySettings qualitySettings;
    {
        std::scoped_lock locker(m_mutex);
        qualitySettings = m_qualitySettings;
    }
    applyQualityToClient(cl, qualitySettings, colorDepth() == bpp8);
    if (!canUseCursorShapes(cl)) {
        cl->appData.useRemoteCursor = false;
        Q_EMIT localCursorNeeded(); // QEMU doesn't draw its cursor either
    }

    SetFormatAndEncodings(cl);
    qCDebug(KRDC) << "Client created: bpp=" << cl->format.bitsPerPixel << "encodings=" << cl->appData.encodingsString
                  << "compress=" << cl->appData.compressLevel << "jpeg=" << bool(cl->appData.enableJPEG) << "quality=" << cl->appData.qualityLevel;
    return true;
}

void VncClientThread::updatefbPartial(int x, int y, int w, int h)
{
    if (w <= 0 || h <= 0) {
        return;
    }

    m_frameDirtyRegion += QRect(x, y, w, h);
    if (m_frameDirtyRegion.rectCount() > MAX_DIRTY_RECTS) {
        m_frameDirtyRegion = QRegion(m_frameDirtyRegion.boundingRect());
    }
}

static QImage::Format imageFormat(VncClientThread::ColorDepth colorDepth)
{
    switch (colorDepth) {
    case VncClientThread::bpp8:
        return QImage::Format_Indexed8;
    case VncClientThread::bpp16:
        return QImage::Format_RGB16;
    case VncClientThread::bpp32:
    default:
        return QImage::Format_RGB32;
    }
}

// Copy a region of a frame buffer with the image's size and format, and rows without padding.
static void copyRegion(const uint8_t *frameBuffer, QImage &image, const QRegion &region)
{
    const int width = image.width();
    const int bpp = image.depth() / 8;
    const int srcStride = width * bpp;
    const int dstStride = image.bytesPerLine();
    uchar *dstBase = image.bits();
    for (const QRect &r : region) {
        if (r.width() == width && srcStride == dstStride) {
            std::memcpy(dstBase + static_cast<qsizetype>(r.y()) * dstStride,
                        frameBuffer + static_cast<qsizetype>(r.y()) * srcStride,
                        static_cast<std::size_t>(r.height()) * srcStride);
        } else {
            const std::size_t rowBytes = static_cast<std::size_t>(r.width()) * bpp;
            for (int y = r.y(); y <= r.bottom(); ++y) {
                std::memcpy(dstBase + static_cast<qsizetype>(y) * dstStride + static_cast<qsizetype>(r.x()) * bpp,
                            frameBuffer + static_cast<qsizetype>(y) * srcStride + static_cast<qsizetype>(r.x()) * bpp,
                            rowBytes);
            }
        }
    }
}

void VncClientThread::updatefbFinished()
{
    QRegion dirty = std::exchange(m_frameDirtyRegion, QRegion());
    const bool reallocated = std::exchange(m_frameReallocated, false);

    if (isInterruptionRequested()) {
        return;
    }

    const int width = cl->width;
    const int height = cl->height;
    if (width <= 0 || height <= 0 || !cl->frameBuffer) {
        return;
    }

    const QImage::Format format = imageFormat(colorDepth());
    const QRect bounds(0, 0, width, height);
    dirty &= bounds;

    bool shouldEmit = false;
    {
        std::scoped_lock locker(m_imageMutex);
        const bool resized = reallocated || m_image.width() != width || m_image.height() != height || m_image.format() != format;
        if (resized) {
            m_image = QImage(width, height, format);
            if (m_image.isNull()) {
                qCWarning(KRDC) << "Failed to allocate VNC frame image" << width << height;
                return;
            }
            if (format == QImage::Format_Indexed8) {
                m_image.setColorTable(m_colorTable);
            }
            dirty = QRegion(bounds);
            m_dirtyRegion = QRegion(bounds);
        } else if (dirty.isEmpty()) {
            return;
        }

        copyRegion(cl->frameBuffer, m_image, dirty);

        if (!resized) {
            m_dirtyRegion += dirty;
            if (m_dirtyRegion.rectCount() > MAX_DIRTY_RECTS) {
                m_dirtyRegion = QRegion(m_dirtyRegion.boundingRect());
            }
        }

        if (!m_updatePending) {
            m_updatePending = true;
            shouldEmit = true;
        }
    }

    if (shouldEmit) {
        Q_EMIT imageUpdated();
    }
}

void VncClientThread::cuttext(const char *text, int textlen, bool utf8)
{
    QString cutText;
    if (utf8) {
        // The last byte is a null terminator
        cutText = QString::fromUtf8(text, textlen - 1);
    } else {
        cutText = QString::fromLatin1(text, textlen);
    }
    qCDebug(KRDC) << cutText;

    if (!cutText.isEmpty()) {
        Q_EMIT gotCut(cutText);
    }
}

bool VncClientThread::waitForCredentials(bool includingUsername, QString &password, QString &username)
{
    std::unique_lock locker(m_credentialMutex);
    if (isInterruptionRequested()) {
        m_credentialsCanceled = true;
        return false;
    }
    m_credentialState = CredentialState::Waiting;
    locker.unlock();

    Q_EMIT passwordRequest(includingUsername, std::exchange(m_passwordRejected, false));

    locker.lock();
    m_credentialCondition.wait(locker, [this]() {
        return m_credentialState != CredentialState::Waiting || isInterruptionRequested();
    });
    const bool provided = !isInterruptionRequested() && m_credentialState == CredentialState::Provided;
    if (provided) {
        password = m_password;
        username = m_username;
        m_password.clear();
    } else {
        m_credentialsCanceled = true;
    }
    m_credentialState = CredentialState::Idle;
    return provided;
}

char *VncClientThread::passwdHandler()
{
    qCDebug(KRDC) << "password request";

    QString password;
    QString username;
    if (!waitForCredentials(false, password, username)) {
        return nullptr; // makes libvncclient fail the authentication
    }
    {
        std::scoped_lock locker(m_failureMutex);
        m_passwordError = true;
    }
    return strdup(password.toUtf8().constData());
}

rfbCredential *VncClientThread::credentialHandler(int credentialType)
{
    qCDebug(KRDC) << "credential request" << credentialType;

    rfbCredential *cred = nullptr;

    switch (credentialType) {
    case rfbCredentialTypeUser: {
        QString password;
        QString username;
        if (!waitForCredentials(true, password, username)) {
            break; // makes libvncclient fail the authentication
        }
        {
            std::scoped_lock locker(m_failureMutex);
            m_passwordError = true;
        }

        cred = static_cast<rfbCredential *>(std::calloc(1, sizeof(rfbCredential)));
        if (!cred) {
            break;
        }
        cred->userCredential.username = strdup(username.toUtf8().constData());
        cred->userCredential.password = strdup(password.toUtf8().constData());
        break;
    }
    default:
        qCritical(KRDC) << "credential request failed, unsupported credentialType:" << credentialType;
        Q_EMIT outputErrorMessage(FailureReason::UnsupportedAuthenticationType, QString());
        break;
    }
    return cred;
}

void VncClientThread::outputHandler(const char *format, va_list args)
{
    auto message = QString::vasprintf(format, args);

    message = message.trimmed();

    qCDebug(KRDC) << message;

    // Process general authentication failures before more specific authentication failures.
    if (message.contains(QLatin1String("VNC connection failed: Authentication failed"))) {
        setPendingFailure(FailureReason::AuthenticationFailed, message);
    }
    if ((message.contains(QLatin1String("VNC connection failed: Authentication failed, too many tries")))
        || (message.contains(QLatin1String("VNC connection failed: Too many authentication failures")))
        || (message.contains(QLatin1String("VNC authentication failed - too many tries")))) {
        setPendingFailure(FailureReason::TooManyAuthenticationTries, message);
    }

    // With the server's reason, or without one in older protocol versions
    if (message.startsWith(QLatin1String("VNC connection failed: ")) || message == QLatin1String("VNC authentication failed")) {
        std::scoped_lock locker(m_failureMutex);
        m_passwordRejected = m_passwordError; // Before a password was sent, the server refused the connection itself
    }

    // Also matches "Unknown VeNCrypt authentication scheme from VNC server".
    if (message.contains(QLatin1String("authentication scheme from VNC server"))) {
        setPendingFailure(FailureReason::UnsupportedAuthenticationType, message);
    }

    if (message.contains(QLatin1String("VNC server closed connection"))) {
        setPendingFailure(FailureReason::ServerClosedConnection, message);
    }

    if (message.contains(QLatin1String("read ("))) {
        setPendingFailure(FailureReason::ConnectionInterrupted, message);
    }

    // internal messages, not displayed to user
    if (message.contains(QLatin1String("VNC server supports protocol version 3.889"))) { // see https://bugs.kde.org/162640
        Q_EMIT localCursorNeeded();
    }
}

VncClientThread::VncClientThread(QObject *parent)
    : QThread(parent)
    , cl(nullptr)
{
    if (pipe2(m_wakePipe, O_CLOEXEC | O_NONBLOCK) != 0) {
        qCCritical(KRDC) << "Unable to create the wake pipe" << strerror(errno);
    }
    connect(this, &QThread::finished, this, &VncClientThread::checkOutputErrorMessage);
}

VncClientThread::~VncClientThread()
{
    clientDestroy();
    for (const int fd : m_wakePipe) {
        if (fd >= 0) {
            close(fd);
        }
    }
}

void VncClientThread::setPendingFailure(FailureReason reason, const QString &details)
{
    std::scoped_lock locker(m_failureMutex);
    m_pendingFailure = reason;
    m_pendingFailureDetails = details;
    m_failureSet = true;
}

void VncClientThread::checkOutputErrorMessage()
{
    std::optional<FailureReason> pending;
    QString details;
    bool passwordError = false;
    {
        std::scoped_lock locker(m_failureMutex);
        pending = std::exchange(m_pendingFailure, std::nullopt);
        details = std::exchange(m_pendingFailureDetails, QString());
        passwordError = m_passwordError;
    }

    if (pending) {
        const FailureReason reason = *pending;
        qCDebug(KRDC) << reason << details;
        // show authentication failure error only after the 3rd unsuccessful try
        if (reason != FailureReason::AuthenticationFailed || passwordError) {
            Q_EMIT outputErrorMessage(reason, details);
        }
    }
}

void VncClientThread::setHost(const QString &host)
{
    std::scoped_lock locker(m_mutex);
    m_host = host;
}

void VncClientThread::setPort(int port)
{
    std::scoped_lock locker(m_mutex);
    m_port = port;
}

void VncClientThread::setServerDrawsCursor(bool serverDraws)
{
    std::scoped_lock locker(m_mutex);
    if (m_serverDrawsCursor == serverDraws) {
        return;
    }
    m_serverDrawsCursor = serverDraws;
    if (isRunning()) {
        queueEvent(ServerDrawsCursorEvent{serverDraws});
    }
}

void VncClientThread::setQualitySettings(VncColorDepth colorDepth, const VncQualitySettings &settings)
{
    {
        std::scoped_lock locker(m_mutex);
        m_qualitySettings = settings;
    }
    switch (colorDepth) {
    case VncColorDepth::LowColor8:
        setColorDepth(bpp8);
        break;
    case VncColorDepth::HighColor16:
        setColorDepth(bpp16);
        break;
    case VncColorDepth::TrueColor24:
    case VncColorDepth::Auto:
    default:
        setColorDepth(bpp32);
        break;
    }
}

void VncClientThread::updateQualitySettings(const VncQualitySettings &settings)
{
    std::scoped_lock locker(m_mutex);
    if (m_qualitySettings == settings) {
        return;
    }
    m_qualitySettings = settings;
    if (isRunning()) {
        queueEvent(UpdateQualityEvent{settings});
    }
}

void VncClientThread::setColorDepth(ColorDepth colorDepth)
{
    m_colorDepth = colorDepth;
}

VncClientThread::ColorDepth VncClientThread::colorDepth() const
{
    return m_colorDepth;
}

VncClientThread::FrameUpdate VncClientThread::takePendingUpdate()
{
    std::scoped_lock locker(m_imageMutex);
    FrameUpdate update;
    update.dirtyRegion = std::exchange(m_dirtyRegion, QRegion());
    update.size = m_image.size();
    m_updatePending = false;
    return update;
}

void VncClientThread::provideCredentials(const QString &password, const QString &username)
{
    std::scoped_lock locker(m_credentialMutex);
    m_password = password;
    m_username = username;
    m_credentialState = CredentialState::Provided;
    m_credentialCondition.notify_all();
}

void VncClientThread::cancelCredentials()
{
    std::scoped_lock locker(m_credentialMutex);
    m_credentialState = CredentialState::Canceled;
    m_credentialCondition.notify_all();
}

void VncClientThread::stop()
{
    {
        std::scoped_lock locker(m_credentialMutex);
        requestInterruption();
        m_credentialCondition.notify_all();
    }

    std::shared_ptr<DnsLookup> dnsLookup;
    {
        std::scoped_lock locker(m_mutex);
        if (m_stopSocket >= 0) {
            // Wake reads first so queued key releases can flush before write shutdown.
            shutdown(m_stopSocket, SHUT_RD);
        }
        dnsLookup = m_dnsLookup;
    }
    if (dnsLookup) {
        std::scoped_lock dnsLock(dnsLookup->mutex);
        dnsLookup->canceled = true;
        dnsLookup->cv.notify_all();
    }
}

void VncClientThread::shutdownWrite()
{
    std::scoped_lock locker(m_mutex);
    if (m_stopSocket >= 0) {
        shutdown(m_stopSocket, SHUT_RDWR);
    }
}

bool VncClientThread::clientCreateWithRetries()
{
    while (!isInterruptionRequested()) { // try to connect as long as the server allows
        m_credentialsCanceled = false;
        {
            std::scoped_lock locker(m_failureMutex);
            m_passwordError = false;
        }

        if (clientCreate()) {
            break;
        }

        {
            std::scoped_lock failureLocker(m_failureMutex);
            if (m_passwordError && !isInterruptionRequested() && m_pendingFailure != FailureReason::TooManyAuthenticationTries) {
                // Try again. Drop this attempt's failure, or it would end the connection while the next password dialog is open.
                m_pendingFailure.reset();
                m_pendingFailureDetails.clear();
                continue;
            }
        }
        return false;
    }
    if (isInterruptionRequested()) {
        clientDestroy();
        return false;
    }
    return true;
}

void VncClientThread::queueEvent(ClientEvent event)
{
    m_eventQueue.push_back(std::move(event));
    // A full pipe is fine, as it already wakes the thread.
    [[maybe_unused]] const ssize_t written = write(m_wakePipe[1], "", 1);
}

bool VncClientThread::sendQueuedEvents()
{
    std::unique_lock locker(m_mutex);
    while (!m_eventQueue.empty() && !isInterruptionRequested()) {
        const ClientEvent clientEvent = std::move(m_eventQueue.front());
        m_eventQueue.pop_front();
        locker.unlock();
        const bool ok = std::visit(
            [this](const auto &event) {
                return event.fire(cl);
            },
            clientEvent);
        locker.lock();
        if (!ok) {
            qCritical(KRDC) << "Failed to send VNC client event";
            return false;
        }
    }
    return true;
}

void VncClientThread::flushKeyReleases()
{
    pollfd writable = {cl->sock, POLLOUT, 0};
    std::unique_lock locker(m_mutex);
    while (!m_eventQueue.empty()) {
        const ClientEvent clientEvent = std::move(m_eventQueue.front());
        m_eventQueue.pop_front();
        const auto *key = std::get_if<KeyClientEvent>(&clientEvent);
        if (!key || key->pressed) {
            continue;
        }
        locker.unlock();
        if (poll(&writable, 1, 0) <= 0 || !(writable.revents & POLLOUT) || (writable.revents & (POLLERR | POLLHUP))) {
            break;
        }
        if (!key->fire(cl)) {
            break;
        }
        locker.lock();
    }
}

void VncClientThread::run()
{
#ifdef SIGPIPE
    // Block SIGPIPE on this thread so libvncclient's write() returns EPIPE instead of killing KRDC.
    sigset_t sigpipe;
    sigemptyset(&sigpipe);
    sigaddset(&sigpipe, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &sigpipe, nullptr);
#endif

    if (!clientCreateWithRetries()) {
        return;
    }

    qCDebug(KRDC) << "--------------------- Starting main VNC event loop ---------------------";
    {
        std::scoped_lock locker(m_failureMutex);
        m_failureSet = false;
    }
    bool writeFailed = false;
#if SUPPORT_DESKTOP_RESIZE
    bool resizable = false;
#endif
    while (!isInterruptionRequested()) {
        // The socket may be idle while libvncclient has buffered input.
        const bool buffered = cl->buffered > 0;
        pollfd fds[] = {{cl->sock, POLLIN, 0}, {m_wakePipe[0], POLLIN, 0}};
        const int ready = poll(fds, std::size(fds), buffered ? 0 : -1);
        if (isInterruptionRequested() || (ready < 0 && errno != EINTR)) {
            break;
        }
        if (fds[1].revents) {
            char wakeups[256];
            [[maybe_unused]] const ssize_t drained = read(m_wakePipe[0], wakeups, sizeof(wakeups));
        }
        if ((buffered || fds[0].revents) && !HandleRFBServerMessage(cl)) {
            qCritical(KRDC) << "HandleRFBServerMessage failed";
            writeFailed = true;
            break;
        }
#if SUPPORT_DESKTOP_RESIZE
        // Sent with the ExtendedDesktopSize extension; libvncclient up to 0.9.15 ignores screen id 0 (QEMU, wayvnc)
        if (!resizable && cl->screen.width) {
            resizable = true;
            Q_EMIT desktopResizable();
        }
#endif
        if (!sendQueuedEvents()) {
            writeFailed = true;
            break;
        }
    }

    if (isInterruptionRequested() && !writeFailed && cl && cl->sock >= 0) {
        flushKeyReleases();
    }

    clientDestroy();

    // libvncclient logs only some failures in a way outputHandler() recognizes.
    if (!isInterruptionRequested()) {
        bool failureSet = false;
        {
            std::scoped_lock locker(m_failureMutex);
            failureSet = m_failureSet;
        }
        if (!failureSet) {
            setPendingFailure(FailureReason::ConnectionInterrupted, QStringLiteral("The connection to the server failed."));
        }
    }
}

/**
 * Factor out the initialisation of the VNC client library. Notice this has
 * both static parts as in @see rfbClientLog and @see rfbClientErr,
 * as well as instance local data @see rfbGetClient().
 *
 * On return from here, if cl is set, the connection will have been made else
 * cl will not be set.
 */
bool VncClientThread::clientCreate()
{
    static std::once_flag logHandlersInit;
    std::call_once(logHandlersInit, []() {
        rfbClientLog = outputHandlerStatic;
        rfbClientErr = outputHandlerStatic;
    });

    // 24bit color dept in 32 bits per pixel = default. Will change colordepth and bpp later if needed
    cl = rfbGetClient(8, 3, 4);
    setClientColorDepth(cl, this->colorDepth());
    cl->MallocFrameBuffer = newclientStatic;
    cl->canHandleNewFBSize = true;
    cl->GetPassword = passwdHandlerStatic;
    cl->GetCredential = credentialHandlerStatic;
    cl->GotFrameBufferUpdate = updatefbStaticPartial;
    cl->FinishedFrameBufferUpdate = updateFbStaticFinished;
    cl->GotXCutText = cuttextStatic;
#if SUPPORT_UTF8_CLIPBOARD
    cl->GotXCutTextUTF8 = cuttextUtf8Static;
#endif
    cl->GotCursorShape = cursorShapeHandlerStatic;
    cl->HandleCursorPos = cursorPositionHandlerStatic;
    rfbClientSetClientData(cl, nullptr, this);

    QString host;
    int port = 0;
    {
        std::scoped_lock locker(m_mutex);
        cl->appData.useRemoteCursor = !m_serverDrawsCursor;
        host = m_host;
        port = m_port;
    }

    cl->serverHost = strdup(host.toUtf8().constData());

    cl->serverPort = port;

    qCDebug(KRDC) << "--------------------- trying init ---------------------";

    // Connect here rather than in libvncclient, which reports every connection failure the same way.
    const int sock = connectToServer(cl->connectTimeout);
    if (sock < 0) {
        rfbClientCleanup(cl);
        cl = nullptr;
        return false;
    }
    cl->sock = sock;
    {
        std::scoped_lock locker(m_mutex);
        m_stopSocket = fcntl(sock, F_DUPFD_CLOEXEC, 0);
        if (isInterruptionRequested()) {
            shutdown(sock, SHUT_RDWR); // stop() may have run before there was a socket
        }
    }
    cl->listenSpecified = TRUE; // makes rfbInitClient() use this socket instead of connecting
    {
        std::scoped_lock locker(m_failureMutex);
        m_failureSet = false;
    }

    if (!rfbInitClient(cl, nullptr, nullptr)) {
        closeStopSocket();
        // With listenSpecified, libvncclient says nothing when the server closes the connection
        // before sending its protocol version; that is still the server hanging up.
        bool failureSet = false;
        bool passwordError = false;
        {
            std::scoped_lock locker(m_failureMutex);
            failureSet = m_failureSet;
            passwordError = m_passwordError;
        }
        if (!failureSet && !passwordError && !m_credentialsCanceled && !isInterruptionRequested()) {
            setPendingFailure(FailureReason::ServerClosedConnection, QStringLiteral("The server closed the connection before sending its protocol version."));
        }
        qCCritical(KRDC) << "rfbInitClient failed";
        cl = nullptr;
        return false;
    }

    Q_EMIT clientConnected();
    clientSetKeepalive();
    return true;
}

// How much an errno from connect() says about the server: a refusal means it is up.
static int failureRank(int error)
{
    switch (error) {
    case ECONNREFUSED:
        return 3;
    case ETIMEDOUT:
        return 2;
    case EHOSTUNREACH:
    case ENETUNREACH:
        return 1;
    default:
        return 0;
    }
}

addrinfo *VncClientThread::lookUpHost(const QString &hostName, int portNumber)
{
    addrinfo *addresses = nullptr;
    const QByteArray host = hostName.toUtf8();
    const QByteArray port = QByteArray::number(portNumber);

    auto lookup = std::make_shared<DnsLookup>();
    {
        std::scoped_lock locker(m_mutex);
        if (isInterruptionRequested()) {
            return nullptr;
        }
        m_dnsLookup = lookup;
    }

    // Run getaddrinfo() on a helper thread with no Qt state so stop() can interrupt a hung lookup.
    std::thread resolver([lookup,
                          hostStr = std::string(host.constData(), static_cast<std::size_t>(host.size())),
                          portStr = std::string(port.constData(), static_cast<std::size_t>(port.size()))]() {
        addrinfo hints = {};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo *res = nullptr;
        const int r = getaddrinfo(hostStr.c_str(), portStr.c_str(), &hints, &res);

        std::scoped_lock locker(lookup->mutex);
        if (lookup->canceled) {
            if (r == 0 && res) {
                freeaddrinfo(res);
            }
            return;
        }
        lookup->result = r;
        lookup->addresses = res;
        lookup->done = true;
        lookup->cv.notify_all();
    });

    int result = 0;
    bool canceled = false;
    {
        std::unique_lock locker(lookup->mutex);
        lookup->cv.wait(locker, [&]() {
            return lookup->done || lookup->canceled || isInterruptionRequested();
        });
        if (!lookup->done) {
            lookup->canceled = true;
            canceled = true;
        } else {
            result = lookup->result;
            addresses = lookup->addresses;
            lookup->addresses = nullptr;
        }
    }

    {
        std::scoped_lock locker(m_mutex);
        m_dnsLookup.reset();
    }

    if (canceled) {
        resolver.detach();
        return nullptr;
    }
    resolver.join();

    if (result) {
        if (!isInterruptionRequested()) {
            setPendingFailure(FailureReason::ServerNotFound, QStringLiteral("getaddrinfo(%1): %2").arg(hostName, QString::fromLocal8Bit(gai_strerror(result))));
        }
        return nullptr;
    }
    return addresses;
}

int VncClientThread::connectToServer(int timeoutSeconds)
{
    QString hostName;
    int portNumber = 0;
    {
        std::scoped_lock locker(m_mutex);
        hostName = m_host;
        portNumber = m_port;
    }

    addrinfo *addresses = lookUpHost(hostName, portNumber);
    if (!addresses) {
        return -1;
    }

    int sock = -1;
    int failure = 0; // the most telling error of all addresses tried
    for (addrinfo *address = addresses; address && sock < 0 && !isInterruptionRequested(); address = address->ai_next) {
        sock = socket(address->ai_family, address->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC, address->ai_protocol);
        int error = sock < 0 ? errno : (::connect(sock, address->ai_addr, address->ai_addrlen) == 0 ? 0 : errno);
        if (error == EINPROGRESS) {
            error = waitForConnected(sock, timeoutSeconds);
        }
        if (error != 0) {
            if (failureRank(error) >= failureRank(failure)) {
                failure = error;
            }
            if (sock >= 0) {
                close(sock);
            }
            sock = -1;
        }
    }
    freeaddrinfo(addresses);

    if (sock < 0) {
        if (!isInterruptionRequested()) {
            const FailureReason reason = failure == ECONNREFUSED    ? FailureReason::ConnectionRefused
                : failure == ETIMEDOUT                              ? FailureReason::NoResponse
                : failure == EHOSTUNREACH || failure == ENETUNREACH ? FailureReason::NetworkUnreachable
                                                                    : FailureReason::CouldNotConnect;
            QUrl address;
            address.setHost(hostName);
            address.setPort(portNumber);
            setPendingFailure(reason, QStringLiteral("connect(%1): %2").arg(address.authority(), QString::fromLocal8Bit(strerror(failure))));
        }
        return -1;
    }

    // as libvncclient sets up its own connections
    const int noDelay = 1;
    setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, &noDelay, sizeof(noDelay));
    return sock;
}

int VncClientThread::waitForConnected(int sock, int timeoutSeconds)
{
    const QDeadlineTimer deadline = timeoutSeconds > 0 ? QDeadlineTimer(std::chrono::seconds(timeoutSeconds)) : QDeadlineTimer(QDeadlineTimer::Forever);
    pollfd pending = {sock, POLLOUT, 0};
    while (!deadline.hasExpired()) {
        // short slices, so quitting does not wait for the connect timeout
        if (isInterruptionRequested()) {
            return ECANCELED;
        }
        const int ready = poll(&pending, 1, static_cast<int>(qMin<qint64>(deadline.remainingTime(), 500)));
        if (ready < 0 && errno != EINTR) {
            return errno;
        }
        if (ready > 0) {
            int error = 0;
            socklen_t length = sizeof(error);
            getsockopt(sock, SOL_SOCKET, SO_ERROR, &error, &length);
            return error;
        }
    }
    return ETIMEDOUT;
}

/**
 * Undo @see clientCreate().
 */
void VncClientThread::clientDestroy()
{
    if (cl) {
        // Disconnect from vnc server & cleanup allocated resources
        rfbClientCleanup(cl);
        cl = nullptr;
    }
    closeStopSocket();
}

void VncClientThread::closeStopSocket()
{
    std::scoped_lock locker(m_mutex);
    if (m_stopSocket >= 0) {
        close(m_stopSocket);
        m_stopSocket = -1;
    }
}

/**
 * The VNC client library does not make use of keepalives. We go behind its
 * back to set it up.
 */
void VncClientThread::clientSetKeepalive()
{
    const int intervalSeconds = 1;
    const int failedProbes = 3;
    int optval;
    socklen_t optlen = sizeof(optval);

    // Try to set the option active
    optval = 1;
    if (setsockopt(cl->sock, SOL_SOCKET, SO_KEEPALIVE, &optval, optlen) < 0) {
        qCritical(KRDC) << "setsockopt(SO_KEEPALIVE)" << strerror(errno);
        return;
    }

    optval = intervalSeconds;
    if (setsockopt(cl->sock, IPPROTO_TCP, TCP_KEEPIDLE, &optval, optlen) < 0) {
        qCritical(KRDC) << "setsockopt(TCP_KEEPIDLE)" << strerror(errno);
        return;
    }

    optval = intervalSeconds;
    if (setsockopt(cl->sock, IPPROTO_TCP, TCP_KEEPINTVL, &optval, optlen) < 0) {
        qCritical(KRDC) << "setsockopt(TCP_KEEPINTVL)" << strerror(errno);
        return;
    }

    optval = failedProbes;
    if (setsockopt(cl->sock, IPPROTO_TCP, TCP_KEEPCNT, &optval, optlen) < 0) {
        qCritical(KRDC) << "setsockopt(TCP_KEEPCNT)" << strerror(errno);
        return;
    }
    qCDebug(KRDC) << "TCP keepalive set";
}

bool ServerDrawsCursorEvent::fire(rfbClient *cl) const
{
    const bool useShapes = !serverDraws && canUseCursorShapes(cl);
    if (useShapes == bool(cl->appData.useRemoteCursor)) {
        return true;
    }
    // libvncclient's "remote cursor" is the cursor shape sent for the client to draw
    cl->appData.useRemoteCursor = useShapes;
    if (useShapes) {
        return SetFormatAndEncodings(cl);
    }

    // TigerVNC disconnects if the pixel format, which SetFormatAndEncodings() repeats, comes before the end of cursor shapes
    static constexpr char rawOnly[] = {rfbSetEncodings, 0, 0, 1, 0, 0, 0, rfbEncodingRaw}; // padding, count and encoding
    // The full update makes TigerVNC keep track of the cursor it draws, or it never erases the first one
    return WriteToRFBServer(cl, rawOnly, sizeof(rawOnly)) && SetFormatAndEncodings(cl) && SendFramebufferUpdateRequest(cl, 0, 0, cl->width, cl->height, FALSE);
}

bool UpdateQualityEvent::fire(rfbClient *cl) const
{
    applyQualityToClient(cl, settings, cl->format.bitsPerPixel == 8);
    qCDebug(KRDC) << "Updated VNC quality live: bpp=" << cl->format.bitsPerPixel << "encodings=" << cl->appData.encodingsString
                  << "compress=" << cl->appData.compressLevel << "jpeg=" << bool(cl->appData.enableJPEG) << "quality=" << cl->appData.qualityLevel;
    return SetFormatAndEncodings(cl);
}

bool PointerClientEvent::fire(rfbClient *cl) const
{
    return SendPointerEvent(cl, x, y, buttonMask);
}

bool KeyClientEvent::fire(rfbClient *cl) const
{
    // The server maps the scan code with its own layout, so keys need not exist on its keymap
    if (keycode && SupportsClient2Server(cl, rfbQemuEvent)) {
        return SendExtendedKeyEvent(cl, key, keycode, pressed);
    }
    return SendKeyEvent(cl, key, pressed);
}

bool ClientCutEvent::fire(rfbClient *cl) const
{
    QByteArray latin1Bytes = text.toLatin1();

#if SUPPORT_UTF8_CLIPBOARD
    QByteArray utf8Bytes = text.toUtf8();
    rfbBool sendUtf8Result = SendClientCutTextUTF8(cl, utf8Bytes.data(), utf8Bytes.length());
    if (!sendUtf8Result) {
        // Some VNC servers may not support UTF-8 cut text, fallback to Latin1 if needed.
        qCDebug(KRDC) << "SendClientCutTextUTF8 failed, falling back to latin1";
        rfbBool sendLatin1Result = SendClientCutText(cl, latin1Bytes.data(), latin1Bytes.length());
        if (!sendLatin1Result) {
            qCDebug(KRDC) << "SendClientCutText failed";
            return false;
        }
    }
    return true;
#else
    rfbBool sendResult = SendClientCutText(cl, latin1Bytes.data(), latin1Bytes.length());
    if (!sendResult) {
        qCDebug(KRDC) << "SendClientCutText failed";
        return false;
    }
    return true;
#endif
}

bool ResizeDesktopEvent::fire(rfbClient *cl) const
{
    qCDebug(KRDC) << "Requesting desktop size" << size;
#if SUPPORT_DESKTOP_RESIZE
    // libvncclient's SendExtDesktopSize() sends uninitialized screen data up to 0.9.15, which servers can refuse
    struct {
        rfbSetDesktopSizeMsg header;
        rfbExtDesktopScreen screen;
    } message{};
    static_assert(sizeof(message) == sz_rfbSetDesktopSizeMsg + sz_rfbExtDesktopScreen);
    message.header.type = rfbSetDesktopSize;
    message.header.width = message.screen.width = qToBigEndian<quint16>(size.width());
    message.header.height = message.screen.height = qToBigEndian<quint16>(size.height());
    message.header.numberOfScreens = 1;
    message.screen.id = cl->screen.id;
    message.screen.flags = cl->screen.flags;
    return WriteToRFBServer(cl, reinterpret_cast<const char *>(&message), sizeof(message));
#else
    Q_UNUSED(cl)
    return true;
#endif
}

void VncClientThread::mouseEvent(int x, int y, int buttonMask)
{
    if (!isRunning()) {
        return;
    }

    std::scoped_lock lock(m_mutex);
    queueEvent(PointerClientEvent{x, y, buttonMask});
}

void VncClientThread::keyEvent(int key, quint32 keycode, bool pressed)
{
    if (!isRunning()) {
        return;
    }

    std::scoped_lock lock(m_mutex);
    queueEvent(KeyClientEvent{key, keycode, pressed});
}

void VncClientThread::clientCut(const QString &text)
{
    if (!isRunning()) {
        return;
    }

    std::scoped_lock lock(m_mutex);
    queueEvent(ClientCutEvent{text});
}

void VncClientThread::resizeDesktop(const QSize &size)
{
    if (!isRunning()) {
        return;
    }

    std::scoped_lock lock(m_mutex);
    queueEvent(ResizeDesktopEvent{size});
}
