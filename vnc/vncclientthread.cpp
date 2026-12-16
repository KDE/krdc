/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "vncclientthread.h"
#include "krdc_debug.h"

#include <QDeadlineTimer>
#include <QUrl>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

// for detecting intel AMT KVM vnc server
static const QString INTEL_AMT_KVM_STRING = QLatin1String("Intel(r) AMT KVM");
// Collapse complex dirty regions to their bounding rect to bound region and copy overhead.
static constexpr int MAX_DIRTY_RECTS = 64;

// Dispatch from this static callback context to the member context.
rfbBool VncClientThread::newclientStatic(rfbClient *cl)
{
    VncClientThread *t = (VncClientThread *)rfbClientGetClientData(cl, nullptr);
    Q_ASSERT(t);

    return t->newclient();
}

// Dispatch from this static callback context to the member context.
void VncClientThread::updatefbStaticPartial(rfbClient *cl, int x, int y, int w, int h)
{
    VncClientThread *t = (VncClientThread *)rfbClientGetClientData(cl, nullptr);
    Q_ASSERT(t);

    return t->updatefbPartial(x, y, w, h);
}

// Dispatch from this static callback context to the member context.
void VncClientThread::updateFbStaticFinished(rfbClient *cl)
{
    VncClientThread *t = (VncClientThread *)rfbClientGetClientData(cl, nullptr);
    Q_ASSERT(t);

    return t->updatefbFinished();
}

// Dispatch from this static callback context to the member context.
void VncClientThread::cuttextStatic(rfbClient *cl, const char *text, int textlen)
{
    VncClientThread *t = (VncClientThread *)rfbClientGetClientData(cl, nullptr);
    Q_ASSERT(t);

    t->cuttext(text, textlen, false);
}

// Dispatch from this static callback context to the member context.
void VncClientThread::cuttextUtf8Static(rfbClient *cl, const char *text, int textlen)
{
    VncClientThread *t = (VncClientThread *)rfbClientGetClientData(cl, nullptr);
    Q_ASSERT(t);

    t->cuttext(text, textlen, true);
}

// Dispatch from this static callback context to the member context.
char *VncClientThread::passwdHandlerStatic(rfbClient *cl)
{
    VncClientThread *t = (VncClientThread *)rfbClientGetClientData(cl, nullptr);
    Q_ASSERT(t);

    return t->passwdHandler();
}

// Dispatch from this static callback context to the member context.
rfbCredential *VncClientThread::credentialHandlerStatic(rfbClient *cl, int credentialType)
{
    VncClientThread *t = (VncClientThread *)rfbClientGetClientData(cl, nullptr);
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
    VncClientThread *t = (VncClientThread *)rfbClientGetClientData(cl, nullptr);
    Q_ASSERT(t);

    if (width <= 0 || height <= 0 || !cl->rcSource || !cl->rcMask) {
        return;
    }

    // Set stride explicitly: VNC cursor rows are not necessarily 32-bit aligned.
    QImage cursorImg;
    switch (bpp) {
    case 4:
        cursorImg = QImage(cl->rcSource, width, height, bpp * width, QImage::Format_RGB32);
        break;
    case 2:
        cursorImg = QImage(cl->rcSource, width, height, bpp * width, QImage::Format_RGB16);
        break;
    case 1:
        cursorImg = QImage(cl->rcSource, width, height, bpp * width, QImage::Format_Indexed8);
        cursorImg.setColorTable(t->m_colorTable);
        break;
    default:
        qCWarning(KRDC) << "Unsupported bpp value for cursor shape:" << bpp;
        return;
    }

    // Build an owning ARGB32 image so QPixmap/QCursor are constructed only on the GUI thread.
    QImage argb = cursorImg.convertToFormat(QImage::Format_ARGB32);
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

void VncClientThread::setClientColorDepth(rfbClient *cl, VncClientThread::ColorDepth cd)
{
    switch (cd) {
    case bpp8:
        if (m_colorTable.isEmpty()) {
            m_colorTable.resize(256);
            int r, g, b;
            for (int i = 0; i < 256; ++i) {
                // pick out the red (3 bits), green (3 bits) and blue (2 bits) bits and make them maximum significant in 8bits
                // this gives a colortable for 8bit true colors
                r = (i & 0x07) << 5;
                g = (i & 0x38) << 2;
                b = i & 0xc0;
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

    switch (quality()) {
    case RemoteView::High:
        cl->appData.encodingsString = "copyrect zlib hextile raw";
        cl->appData.compressLevel = 0;
        cl->appData.qualityLevel = 9;
        break;
    case RemoteView::Medium:
        cl->appData.encodingsString = "copyrect tight zrle ultra zlib hextile corre rre raw";
        cl->appData.compressLevel = 5;
        cl->appData.qualityLevel = 7;
        break;
    case RemoteView::Low:
    case RemoteView::Unknown:
    default:
        // bpp8 and tight encoding is not supported in libvnc
        cl->appData.encodingsString = "copyrect zrle ultra zlib hextile corre rre raw";
        cl->appData.compressLevel = 9;
        cl->appData.qualityLevel = 1;
    }

    SetFormatAndEncodings(cl);
    qCDebug(KRDC) << "Client created";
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

    QImage::Format format;
    int bpp;
    switch (colorDepth()) {
    case bpp8:
        format = QImage::Format_Indexed8;
        bpp = 1;
        break;
    case bpp16:
        format = QImage::Format_RGB16;
        bpp = 2;
        break;
    case bpp32:
    default:
        format = QImage::Format_RGB32;
        bpp = 4;
        break;
    }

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

        const int srcStride = width * bpp;
        const int dstStride = m_image.bytesPerLine();
        uchar *dstBase = m_image.bits();
        const uint8_t *srcBase = cl->frameBuffer;
        for (const QRect &r : dirty) {
            if (r.width() == width && srcStride == dstStride) {
                std::memcpy(dstBase + static_cast<qsizetype>(r.y()) * dstStride,
                            srcBase + static_cast<qsizetype>(r.y()) * srcStride,
                            static_cast<std::size_t>(r.height()) * srcStride);
            } else {
                const std::size_t rowBytes = static_cast<std::size_t>(r.width()) * bpp;
                for (int y = r.y(); y <= r.bottom(); ++y) {
                    std::memcpy(dstBase + static_cast<qsizetype>(y) * dstStride + static_cast<qsizetype>(r.x()) * bpp,
                                srcBase + static_cast<qsizetype>(y) * srcStride + static_cast<qsizetype>(r.x()) * bpp,
                                rowBytes);
                }
            }
        }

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
        emitGotCut(cutText);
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

    Q_EMIT passwordRequest(includingUsername);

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

        cred = new rfbCredential;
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
        || (message.contains(QLatin1String("VNC connection failed: Too many authentication failures")))) {
        setPendingFailure(FailureReason::TooManyAuthenticationTries, message);
    }

    if (message.contains(QLatin1String("VNC server closed connection"))) {
        setPendingFailure(FailureReason::ServerClosedConnection, message);
    }

    if (message.contains(QLatin1String("read ("))) {
        setPendingFailure(FailureReason::ConnectionInterrupted, message);
    }

    // internal messages, not displayed to user
    if (message.contains(QLatin1String("VNC server supports protocol version 3.889"))) { // see https://bugs.kde.org/162640
        Q_EMIT outputErrorMessage(FailureReason::AppleCompatibility, QString());
    }
}

VncClientThread::VncClientThread(QObject *parent)
    : QThread(parent)
    , cl(nullptr)
{
    connect(this, &QThread::finished, this, &VncClientThread::checkOutputErrorMessage);
}

VncClientThread::~VncClientThread()
{
    clientDestroy();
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
        if (reason != FailureReason::AuthenticationFailed || passwordError)
            Q_EMIT outputErrorMessage(reason, details);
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

void VncClientThread::setShowLocalCursor(bool show)
{
    std::scoped_lock locker(m_mutex);
    m_showLocalCursor = show;
    if (isRunning()) {
        m_eventQueue.push_back(std::make_unique<ShowLocalCursorEvent>(show));
    }
}

void VncClientThread::setQuality(RemoteView::Quality quality)
{
    m_quality = quality;
    // set color depth dependent on quality
    switch (quality) {
    case RemoteView::Low:
        setColorDepth(bpp8);
        break;
    case RemoteView::High:
        setColorDepth(bpp32);
        break;
    case RemoteView::Medium:
    default:
        setColorDepth(bpp16);
    }
}

void VncClientThread::setColorDepth(ColorDepth colorDepth)
{
    m_colorDepth = colorDepth;
}

RemoteView::Quality VncClientThread::quality() const
{
    return m_quality;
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

void VncClientThread::emitGotCut(const QString &text)
{
    Q_EMIT gotCut(text);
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

    // Wake up a read from a stalled server. Not SHUT_RDWR: libvncclient's writes would raise SIGPIPE.
    std::scoped_lock locker(m_mutex);
    if (m_stopSocket >= 0) {
        shutdown(m_stopSocket, SHUT_RD);
    }
}

void VncClientThread::run()
{
    while (!isInterruptionRequested()) { // try to connect as long as the server allows
        m_credentialsCanceled = false;
        {
            std::scoped_lock locker(m_failureMutex);
            m_passwordError = false;
        }

        if (clientCreate()) {
            // The initial connection attempt worked!
            break;
        }

        {
            std::scoped_lock failureLocker(m_failureMutex);
            if (m_passwordError && !isInterruptionRequested() && m_pendingFailure != FailureReason::TooManyAuthenticationTries) {
                // Try again. Drop this attempt's failure, or it would quit the view while the next password dialog is open.
                m_pendingFailure.reset();
                m_pendingFailureDetails.clear();
                continue;
            }
        }

        // The initial connection attempt failed, and not because of a
        // password problem. Bail out.
        return;
    }
    if (isInterruptionRequested()) {
        clientDestroy();
        return;
    }

    qCDebug(KRDC) << "--------------------- Starting main VNC event loop ---------------------";
    {
        std::scoped_lock locker(m_failureMutex);
        m_failureSet = false;
    }
    while (!isInterruptionRequested()) {
        // WaitForMessage only checks the socket, which may be idle while libvncclient has buffered input.
        const int i = cl->buffered > 0 ? 1 : WaitForMessage(cl, 500);
        if (isInterruptionRequested() || i < 0) {
            break;
        }
        if (i && !HandleRFBServerMessage(cl)) {
            qCritical(KRDC) << "HandleRFBServerMessage failed";
            break;
        }

        std::unique_lock locker(m_mutex);
        while (!m_eventQueue.empty()) {
            std::unique_ptr<ClientEvent> clientEvent = std::move(m_eventQueue.front());
            m_eventQueue.pop_front();
            locker.unlock();
            clientEvent->fire(cl);
            locker.lock();
        }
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
    rfbClientSetClientData(cl, nullptr, this);

    QString host;
    int port = 0;
    {
        std::scoped_lock locker(m_mutex);
        cl->appData.useRemoteCursor = m_showLocalCursor;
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
            shutdown(sock, SHUT_RD); // stop() may have run before there was a socket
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

int VncClientThread::connectToServer(int timeoutSeconds)
{
    QString hostName;
    int portNumber = 0;
    {
        std::scoped_lock locker(m_mutex);
        hostName = m_host;
        portNumber = m_port;
    }

    addrinfo hints = {};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo *addresses = nullptr;
    const QByteArray host = hostName.toUtf8();
    const QByteArray port = QByteArray::number(portNumber);
    if (const int result = getaddrinfo(host.constData(), port.constData(), &hints, &addresses)) {
        setPendingFailure(FailureReason::ServerNotFound, QStringLiteral("getaddrinfo(%1): %2").arg(hostName, QString::fromLocal8Bit(gai_strerror(result))));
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

ClientEvent::~ClientEvent()
{
}

void ShowLocalCursorEvent::fire(rfbClient *cl)
{
    // From the server's point of view, "remote" cursor is the one local to the client.
    cl->appData.useRemoteCursor = m_show;
    SetFormatAndEncodings(cl);
}

void PointerClientEvent::fire(rfbClient *cl)
{
    SendPointerEvent(cl, m_x, m_y, m_buttonMask);
}

void KeyClientEvent::fire(rfbClient *cl)
{
    SendKeyEvent(cl, m_key, m_pressed);
}

void ClientCutEvent::fire(rfbClient *cl)
{
    QByteArray latin1Bytes = text.toLatin1();
    QByteArray utf8Bytes = text.toUtf8();

#if SUPPORT_UTF8_CLIPBOARD
    rfbBool sendUtf8Result = SendClientCutTextUTF8(cl, utf8Bytes.data(), utf8Bytes.length());
    if (!sendUtf8Result) {
        // Some VNC servers may not support UTF-8 cut text, fallback to Latin1 if needed.
        qCDebug(KRDC) << "SendClientCutTextUTF8 failed, falling back to latin1";
        rfbBool sendLatin1Result = SendClientCutText(cl, latin1Bytes.data(), latin1Bytes.length());
        if (!sendLatin1Result) {
            qCDebug(KRDC) << "SendClientCutText failed";
        }
    }
#else
    rfbBool sendResult = SendClientCutText(cl, latin1Bytes.data(), latin1Bytes.length());
    if (!sendResult) {
        qCDebug(KRDC) << "SendClientCutText failed";
    }
#endif
}

void VncClientThread::mouseEvent(int x, int y, int buttonMask)
{
    if (!isRunning()) {
        return;
    }

    std::scoped_lock lock(m_mutex);
    m_eventQueue.push_back(std::make_unique<PointerClientEvent>(x, y, buttonMask));
}

void VncClientThread::keyEvent(int key, bool pressed)
{
    if (!isRunning()) {
        return;
    }

    std::scoped_lock lock(m_mutex);
    m_eventQueue.push_back(std::make_unique<KeyClientEvent>(key, pressed));
}

void VncClientThread::clientCut(const QString &text)
{
    if (!isRunning()) {
        return;
    }

    std::scoped_lock lock(m_mutex);
    m_eventQueue.push_back(std::make_unique<ClientCutEvent>(text));
}
