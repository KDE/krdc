/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "fakevncserver.h"

#include <QSocketNotifier>
#include <QtEndian>

#include <poll.h>
#include <sys/socket.h>

#include <mutex>
#include <span>
#include <utility>

static FakeVncServer *serverOf(rfbClientPtr cl)
{
    return cl && cl->screen ? static_cast<FakeVncServer *>(cl->screen->screenData) : nullptr;
}

static constexpr int FramebufferWidth = 100;
static constexpr int FramebufferHeight = 100;

FakeVncServer::FakeVncServer()
    : FakeVncServer(Options{})
{
}

FakeVncServer::FakeVncServer(const Options &options)
    : m_desktopName(options.desktopName)
    , m_qemuExtendedKeys(options.qemuExtendedKeys)
    , m_password(options.password)
    , m_framebuffer(static_cast<std::size_t>(FramebufferWidth) * static_cast<std::size_t>(FramebufferHeight) * 4, 0)
{
    static std::once_flag once;
    std::call_once(once, [] {
        rfbLogEnable(0);
        static int pseudoEncodings[] = {static_cast<int>(rfbEncodingQemuExtendedKeyEvent), 0};
        static rfbProtocolExtension extension = {};
        extension.newClient = onQemuNewClient;
        extension.pseudoEncodings = pseudoEncodings;
        extension.enablePseudoEncoding = onQemuEnablePseudoEncoding;
        extension.handleMessage = onQemuHandleMessage;
        rfbRegisterProtocolExtension(&extension);
    });

    int argc = 0;
    m_screen = rfbGetScreen(&argc, nullptr, FramebufferWidth, FramebufferHeight, 8, 3, 4);
    if (!m_screen) {
        qFatal("Cannot create VNC screen");
    }
    m_screen->port = 0;
    m_screen->ipv6port = 0;
    m_screen->autoPort = FALSE;
    m_screen->deferUpdateTime = 0;
    m_screen->alwaysShared = TRUE;
    m_screen->screenData = this;
    m_screen->desktopName = m_desktopName.constData();
    m_screen->frameBuffer = m_framebuffer.data();
    m_screen->kbdAddEvent = onKeyEvent;
    m_screen->ptrAddEvent = onPointerEvent;
    m_screen->setXCutText = onCutText;
    m_screen->setDesktopSizeHook = onSetDesktopSize;
#ifdef LIBVNCSERVER_HAVE_LIBZ
    m_screen->setXCutTextUTF8 = onCutTextUtf8;
#endif
    if (!m_password.isEmpty()) {
        m_screen->authPasswdData = static_cast<void *>(m_passwordList);
        m_screen->passwordCheck = checkPassword;
    }
    rfbInitServer(m_screen);

    if (!listen(QHostAddress::LocalHost)) {
        qFatal("Cannot listen: %s", qPrintable(errorString()));
    }
}

FakeVncServer::~FakeVncServer()
{
    close();
    closeClient();
    if (m_screen) {
        rfbScreenCleanup(m_screen);
        m_screen = nullptr;
    }
}

void FakeVncServer::closeClient()
{
    if (QSocketNotifier *notifier = std::exchange(m_notifier, nullptr)) {
        notifier->setEnabled(false);
        notifier->disconnect(this);
        notifier->deleteLater();
    }
    if (rfbClientPtr cl = std::exchange(m_client, nullptr)) {
        if (cl->sock != RFB_INVALID_SOCKET) {
            rfbCloseClient(cl);
        }
        rfbClientConnectionGone(cl);
    }
    m_qemuAckPending = false;
}

void FakeVncServer::incomingConnection(qintptr socket)
{
    closeClient();
    keyboardEvents.clear();
    pointerEvents.clear();
    cutTexts.clear();
    desktopSizeRequests.clear();
    ++m_connectionCount;

    m_client = rfbNewClient(m_screen, int(socket));
    if (!m_client) {
        qFatal("Cannot create VNC client");
    }

    m_notifier = new QSocketNotifier(socket, QSocketNotifier::Read, this);
    connect(m_notifier, &QSocketNotifier::activated, this, &FakeVncServer::processReadable);
}

void FakeVncServer::processReadable()
{
    while (m_client && m_client->sock != RFB_INVALID_SOCKET) {
        pollfd pfd = {m_client->sock, POLLIN, 0};
        if (poll(&pfd, 1, 0) <= 0) {
            break;
        }
        rfbProcessClientMessage(m_client);
        if (m_client->sock != RFB_INVALID_SOCKET) {
            sendQemuExtendedKeyAck();
            rfbUpdateClient(m_client);
        }
        // Reading or writing may have found that the client is gone
        if (m_client->sock == RFB_INVALID_SOCKET) {
            closeClient();
        }
    }
}

void FakeVncServer::sendQemuExtendedKeyAck()
{
    if (!m_client || m_client->state != rfbClientRec::RFB_NORMAL || !m_qemuAckPending) {
        return;
    }
    m_qemuAckPending = false;
    // libvncserver's SupportedMessages does not include rfbQemuEvent and would clear its bit on the client
    m_client->enableSupportedMessages = FALSE;
    struct {
        rfbFramebufferUpdateMsg header;
        rfbFramebufferUpdateRectHeader rect;
    } ack{};
    static_assert(sizeof(ack) == sz_rfbFramebufferUpdateMsg + sz_rfbFramebufferUpdateRectHeader);
    ack.header.type = rfbFramebufferUpdate;
    ack.header.nRects = Swap16IfLE(1);
    ack.rect.encoding = Swap32IfLE(rfbEncodingQemuExtendedKeyEvent);
    rfbWriteExact(m_client, reinterpret_cast<const char *>(&ack), sizeof(ack));
}

void FakeVncServer::sendServerCutText(const QString &text)
{
    if (!m_screen) {
        return;
    }
    QByteArray latin1 = text.toLatin1();
#ifdef LIBVNCSERVER_HAVE_LIBZ
    QByteArray utf8 = text.toUtf8();
    rfbSendServerCutTextUTF8(m_screen, utf8.data(), int(utf8.size()), latin1.data(), int(latin1.size()));
#else
    rfbSendServerCutText(m_screen, latin1.data(), int(latin1.size()));
#endif
}

void FakeVncServer::moveCursor(const QPoint &position)
{
    m_screen->cursorX = position.x();
    m_screen->cursorY = position.y();
    if (m_client) {
        m_client->cursorWasMoved = TRUE;
        rfbUpdateClient(m_client);
    }
}

bool FakeVncServer::hasClient() const
{
    return m_client != nullptr;
}

int FakeVncServer::connectionCount() const
{
    return m_connectionCount;
}

int FakeVncServer::setEncodingsCount() const
{
    return m_client ? rfbStatGetMessageCountRcvd(m_client, rfbSetEncodings) : 0;
}

FakeVncServer::EncodingState FakeVncServer::encodingState() const
{
    if (!m_client) {
        return {};
    }
    EncodingState state;
    state.bitsPerPixel = m_client->format.bitsPerPixel;
    state.preferredEncoding = m_client->preferredEncoding;
    state.cursorShapes = m_client->enableCursorShapeUpdates;
#ifdef LIBVNCSERVER_HAVE_LIBZ
    state.compressLevel = static_cast<int>(m_client->zlibCompressLevel);
#endif
#if defined(LIBVNCSERVER_HAVE_LIBZ) || defined(LIBVNCSERVER_HAVE_LIBPNG)
    state.jpegQualityLevel = m_client->tightQualityLevel;
#endif
    return state;
}

void FakeVncServer::resetConnection()
{
    const linger discard{.l_onoff = 1, .l_linger = 0};
    setsockopt(m_client->sock, SOL_SOCKET, SO_LINGER, &discard, sizeof(discard));
    closeClient();
}

rfbBool FakeVncServer::checkPassword(rfbClientPtr cl, const char *response, int length)
{
    const LoginAnswer answer = serverOf(cl)->loginAnswer;
    if (answer == LoginAnswer::CheckPassword) {
        return rfbCheckPasswordByList(cl, response, length);
    }
    if (answer == LoginAnswer::Reject) {
        return FALSE;
    }
    if (answer == LoginAnswer::TooManyTries) {
        const quint32 result = qToBigEndian<quint32>(rfbVncAuthTooMany);
        rfbWriteExact(cl, reinterpret_cast<const char *>(&result), sizeof(result));
    }
    shutdown(cl->sock, SHUT_RDWR); // Before libvncserver sends its own answer
    return FALSE;
}

void FakeVncServer::onKeyEvent(rfbBool down, rfbKeySym keySym, rfbClientPtr cl)
{
    if (FakeVncServer *server = serverOf(cl)) {
        server->keyboardEvents << QString::asprintf("sym %#x %s", keySym, down ? "down" : "up");
    }
}

void FakeVncServer::onPointerEvent(int buttonMask, int x, int y, rfbClientPtr cl)
{
    if (FakeVncServer *server = serverOf(cl)) {
        server->pointerEvents.append({buttonMask, x, y});
    }
}

int FakeVncServer::onSetDesktopSize(int width, int height, int numScreens, rfbExtDesktopScreen *screens, rfbClientPtr cl)
{
    FakeVncServer *server = serverOf(cl);
    QString request = QStringLiteral("%1x%2:").arg(width).arg(height);
    for (const rfbExtDesktopScreen &screen : std::span(screens, numScreens)) {
        request += QStringLiteral(" %1+%2+%3 %4x%5").arg(screen.id).arg(screen.x).arg(screen.y).arg(screen.width).arg(screen.height);
    }
    server->desktopSizeRequests << request;

    height -= height % 8;
    std::vector<char> framebuffer(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4, 0);
    rfbNewFramebuffer(server->m_screen, framebuffer.data(), width, height, 8, 3, 4);
    server->m_framebuffer = std::move(framebuffer);
    return rfbExtDesktopSize_Success;
}

void FakeVncServer::onCutText(char *str, int len, rfbClientPtr cl)
{
    if (FakeVncServer *server = serverOf(cl)) {
        server->cutTexts << QString::fromLatin1(str, len);
    }
}

#ifdef LIBVNCSERVER_HAVE_LIBZ
void FakeVncServer::onCutTextUtf8(char *str, int len, rfbClientPtr cl)
{
    if (FakeVncServer *server = serverOf(cl)) {
        if (len > 0 && str[len - 1] == '\0') {
            --len;
        }
        server->cutTexts << QString::fromUtf8(str, len);
    }
}
#endif

rfbBool FakeVncServer::onQemuNewClient(rfbClientPtr cl, void **data)
{
    FakeVncServer *server = serverOf(cl);
    if (!server || !server->m_qemuExtendedKeys) {
        return FALSE;
    }
    *data = server;
    return TRUE;
}

rfbBool FakeVncServer::onQemuEnablePseudoEncoding(rfbClientPtr cl, void **, int encodingNumber)
{
    FakeVncServer *server = serverOf(cl);
    if (!server || !server->m_qemuExtendedKeys) {
        return FALSE;
    }
    if (encodingNumber == static_cast<int>(rfbEncodingQemuExtendedKeyEvent)) {
        server->m_qemuAckPending = true;
        return TRUE;
    }
    return FALSE;
}

rfbBool FakeVncServer::onQemuHandleMessage(rfbClientPtr cl, void *data, const rfbClientToServerMsg *message)
{
    auto *server = static_cast<FakeVncServer *>(data);
    if (!server || message->type != rfbQemuEvent) {
        return FALSE;
    }
    rfbQemuExtendedKeyEventMsg msg{};
    msg.type = message->type;
    if (rfbReadExact(cl, reinterpret_cast<char *>(&msg) + 1, sz_rfbQemuExtendedKeyEventMsg - 1) <= 0) {
        rfbCloseClient(cl);
        return TRUE;
    }
    if (msg.subtype != 0) {
        return FALSE;
    }
    const bool down = Swap16IfLE(msg.down) != 0;
    const uint32_t keysym = Swap32IfLE(msg.keysym);
    const uint32_t keycode = Swap32IfLE(msg.keycode);
    server->keyboardEvents << QString::asprintf("ext %#x %#x %s", keysym, keycode, down ? "down" : "up");
    return TRUE;
}
