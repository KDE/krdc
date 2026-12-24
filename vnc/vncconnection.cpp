/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2021 Rafał Lalik <rafallalik@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "vncconnection.h"
#include "evdev_to_xtkbd.h"
#include "krdc_debug.h"

#include <KLocalizedString>

#include <QCoreApplication>
#include <QCursor>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPixmap>
#include <QTimer>

#include <cstdlib>

// Default VNC port, and the base of display numbers (:1 is port 5901)
static constexpr int DEFAULT_VNC_PORT = 5900;

// The XT scan code of an XKB keycode (evdev + 8), encoded for QEMU extended key events (E0 xx as 0x80 | xx)
static quint32 qemuKeycode(quint32 xkbKeycode)
{
    if (xkbKeycode < 8 || xkbKeycode - 8 >= evdevToXtKbdMap.size()) {
        return 0;
    }
    const quint16 xt = evdevToXtKbdMap[xkbKeycode - 8];
    return (xt & 0x100) ? 0x80 | (xt & 0x7f) : xt;
}

VncConnection::VncConnection(const QUrl &url, const KConfigGroup &configGroup)
    : m_vncThread(new VncClientThread)
    , m_hostSettings(std::make_unique<VncHostSettings>(configGroup))
{
    m_url = url;
    m_host = url.host();
    m_port = url.port();

    if (m_port <= 0) { // port is invalid or empty...
        m_port = DEFAULT_VNC_PORT; // fallback: try an often used VNC port
    }

    if (m_port < 100) { // the user most likely used the short form (e.g. :1)
        m_port += DEFAULT_VNC_PORT;
    }

    // Queued calls posted before disconnect() still arrive after quitting; slots guard on isQuitting().
    connect(m_vncThread, &VncClientThread::imageUpdated, this, &VncConnection::updateImage);
    connect(m_vncThread, &VncClientThread::gotCut, this, &VncConnection::setCut);
    connect(m_vncThread, &VncClientThread::passwordRequest, this, &VncConnection::requestPassword);
    connect(m_vncThread, &VncClientThread::outputErrorMessage, this, &VncConnection::outputErrorMessage);
    connect(m_vncThread, &VncClientThread::clientConnected, this, [this]() {
        if (isQuitting()) {
            return;
        }
        if (status() >= Connecting && status() < Preparing) {
            // The handshake is done; the connection becomes Connected on the first framebuffer update.
            setStatus(Preparing);
        }
    });
    connect(m_vncThread, &VncClientThread::gotCursor, this, [this](const QImage &image, const QPoint &hotspot) {
        if (isQuitting()) {
            return;
        }
        Q_EMIT cursorChanged(QCursor(QPixmap::fromImage(image), hotspot.x(), hotspot.y()));
    });
    connect(m_vncThread, &VncClientThread::localCursorNeeded, this, [this] {
        if (!isQuitting()) {
            Q_EMIT cursorChanged(QCursor(Qt::ArrowCursor));
        }
    });
    connect(m_vncThread, &VncClientThread::cursorMoved, this, [this](const QPoint &position) {
        if (!isQuitting() && m_ignoreCursorMoves.hasExpired()) {
            Q_EMIT cursorMoved(position);
        }
    });
    connect(m_vncThread, &VncClientThread::desktopResizable, this, [this]() {
        if (isQuitting()) {
            return;
        }
        m_requestedDesktopSize = m_framebufferSize;
        Q_EMIT desktopResizable();
    });
}

VncConnection::~VncConnection()
{
    startQuitting();
}

QSize VncConnection::framebufferSize() const
{
    return m_framebufferSize;
}

void VncConnection::withFramebuffer(const std::function<void(const QImage &)> &use)
{
    if (!m_vncThread || isQuitting()) {
        return;
    }
    m_vncThread->withImage([&use](const QImage &image) {
        if (!image.isNull()) {
            use(image);
        }
    });
}

void VncConnection::updateConfiguration()
{
    m_scrollMultiplier = m_hostSettings->scrollMultiplier();

    if (m_vncThread) {
        m_vncThread->updateQualitySettings(m_hostSettings->effectiveQualitySettings());
    }
}

void VncConnection::startQuittingConnection()
{
    qCDebug(KRDC) << "about to quit";

    setStatus(Disconnecting);

    m_password.clear();

    m_vncThread->stop();

    // Disconnect all signals so that we don't get any more callbacks from the client thread
    m_vncThread->disconnect();

    m_framebufferSize = QSize();

    // The thread may be stuck in a connect or handshake: let it delete itself when it exits instead of waiting.
    connect(m_vncThread, &QThread::finished, m_vncThread, &QObject::deleteLater);
    // Wake a write blocked on a stalled server after queued key releases have had a chance to flush.
    QTimer::singleShot(100, m_vncThread, &VncClientThread::shutdownWrite);
    // It must not outlive the application though.
    connect(qApp, &QCoreApplication::aboutToQuit, m_vncThread, [thread = m_vncThread]() {
        thread->shutdownWrite();
        if (!thread->wait(1000)) {
            qCWarning(KRDC) << "VNC client thread did not stop before application exit";
        }
    });
    if (!m_vncThread->isRunning()) {
        m_vncThread->deleteLater(); // may be emitting the signal that got us here
    }
    m_vncThread = nullptr;

    Q_EMIT disconnected();
    setStatus(Disconnected);
}

bool VncConnection::startConnection()
{
    if (!m_vncThread) {
        return false; // the client thread was released by startQuitting()
    }

    m_vncThread->setHost(m_host);
    m_vncThread->setQualitySettings(m_hostSettings->resolvedColorDepth(), m_hostSettings->effectiveQualitySettings());
    m_scrollMultiplier = m_hostSettings->scrollMultiplier();

    setStatus(Connecting);

    m_vncThread->setPort(m_port);
    m_vncThread->start();
    return true;
}

bool VncConnection::supportsScaling() const
{
    return true;
}

bool VncConnection::supportsLocalCursor() const
{
    return true;
}

bool VncConnection::supportsViewOnly() const
{
    return true;
}

bool VncConnection::supportsClipboardSharing() const
{
    return true;
}

void VncConnection::requestPassword(bool includingUsername, bool rejected)
{
    if (isQuitting() || !m_vncThread) {
        return;
    }
    qCDebug(KRDC) << "request password";
    m_savePassword = false;
    m_password.clear();

    setStatus(Authenticating);

    // just try to get the password from the wallet the first time, otherwise it will loop (see issue #226283)
    if (!m_firstPasswordTry) {
        askForPassword(includingUsername, rejected);
        return;
    }
    readWalletPassword([this, includingUsername](const QString &walletPassword) {
        const QString password = walletPassword.isNull() ? m_url.password() : walletPassword;
        if (password.isNull()) {
            askForPassword(includingUsername, false);
            return;
        }
        m_firstPasswordTry = false;
        m_walletPassword = walletPassword;
        m_username = m_url.userName();
        m_password = password;
        m_vncThread->provideCredentials(m_password, m_username);
    });
}

void VncConnection::askForPassword(bool includingUsername, bool rejected)
{
    LoginRequest request;
    if (rejected) {
        request.prompt = i18n("Authentication failed. Please try again.");
    } else if (m_firstPasswordTry) {
        request.prompt = i18n("Access to the system requires a password.");
    } else {
        request.prompt = i18n("The connection was lost during the login. Please try again.");
    }
    request.needsUser = includingUsername;
    request.login.user = m_url.userName();

    const QString urlUsername = m_firstPasswordTry ? m_url.userName() : QString();
    requestLogin(
        request,
        [this, includingUsername, urlUsername](const Login &login, bool savePassword) {
            m_firstPasswordTry = false;
            m_savePassword = savePassword;
            m_password = login.password;
            m_username = includingUsername ? login.user : urlUsername;
            m_vncThread->provideCredentials(m_password, m_username);
        },
        [this] {
            m_vncThread->cancelCredentials();
            cancel();
        });
}

void VncConnection::outputErrorMessage(VncClientThread::FailureReason reason, const QString &details)
{
    if (isQuitting()) {
        return;
    }

    using Reason = VncClientThread::FailureReason;

    qCritical(KRDC) << reason << details;

    // m_host may be a local SSH tunnel

    ConnectionError error;
    switch (reason) {
    case Reason::ServerNotFound:
        error = ConnectionError::create(ConnectionError::Stage::NameResolution, i18nc("@label", "No IP address was found for this name."), details);
        break;
    case Reason::ConnectionRefused:
        error = ConnectionError::networkFailure(ConnectionError::NetworkFailure::Refused, details);
        break;
    case Reason::NoResponse:
        error = ConnectionError::networkFailure(ConnectionError::NetworkFailure::NoResponse, details);
        break;
    case Reason::NetworkUnreachable:
        error = ConnectionError::networkFailure(ConnectionError::NetworkFailure::Unreachable, details);
        break;
    case Reason::CouldNotConnect:
        error = ConnectionError::networkFailure(ConnectionError::NetworkFailure::Unknown, details);
        break;
    case Reason::AuthenticationFailed:
        error = ConnectionError::create(ConnectionError::Stage::Authentication, QString(), details);
        break;
    case Reason::TooManyAuthenticationTries:
        error = ConnectionError::create(ConnectionError::Stage::Authentication,
                                        i18n("VNC authentication failed because of too many authentication tries."),
                                        details);
        error.steps = {
            i18nc("@info", "Wait a few minutes. The server blocks logins for a while after several failed attempts."),
            i18nc("@info", "Then connect again and enter the password carefully."),
        };
        error.actions = ConnectionError::Retry;
        break;
    case Reason::UnsupportedAuthenticationType:
        error = ConnectionError::create(ConnectionError::Stage::Security,
                                        i18nc("@label", "The server requires an authentication method that KRDC does not support."),
                                        details);
        error.steps = {i18nc("@info", "Configure the VNC server to use VNC password authentication.")};
        error.actions = ConnectionError::EditSettings;
        break;
    case Reason::ServerClosedConnection:
        if (status() == Connected) {
            error = ConnectionError::create(ConnectionError::Stage::SessionEnded, QString(), details);
        } else {
            error = ConnectionError::serverClosedDuringSetup(details);
        }
        break;
    case Reason::ConnectionInterrupted:
        error = ConnectionError::create(ConnectionError::Stage::ConnectionLost, QString(), details);
        break;
    }

    // Report first: quitting emits disconnected().
    reportError(error);
    startQuitting();
}

VncHostSettings *VncConnection::hostSettings()
{
    return m_hostSettings.get();
}

void VncConnection::updateImage()
{
    if (isQuitting() || !m_vncThread) {
        return;
    }

    const VncClientThread::FrameUpdate frameUpdate = m_vncThread->takePendingUpdate();
    if (frameUpdate.size.isEmpty()) {
        return;
    }

    const bool resized = m_framebufferSize != frameUpdate.size;
    m_framebufferSize = frameUpdate.size;

    if (!m_initDone) {
        // Setting the same name again could change its encoding, and so the address that settings are saved under
        if (!m_username.isEmpty() && m_username != m_url.userName()) {
            m_url.setUserName(m_username);
        } else if (!m_walletPassword.isNull() && m_password != m_walletPassword && !m_savePassword) {
            // Not when the server rejects it, which can have other reasons, such as a user there declining the connection
            deleteWalletPassword();
        }
        m_walletPassword.clear();
        setStatus(Connected);

        m_initDone = true;
    }

    if (m_savePassword) {
        m_savePassword = false;
        saveWalletPassword(m_password);
    }
    m_password.clear();

    if (resized) {
        Q_EMIT framebufferResized();
    }
    Q_EMIT framebufferUpdated(frameUpdate.dirtyRegion);
}

void VncConnection::setServerDrawsCursor(bool serverDraws)
{
    if (m_vncThread) {
        m_vncThread->setServerDrawsCursor(serverDraws);
    }
}

bool VncConnection::resizesDesktop() const
{
    return m_requestedDesktopSize.isValid() && m_hostSettings->resizeDesktop() && !viewOnly();
}

void VncConnection::requestDesktopSize(const QSize &size)
{
    // Compared with the last request, not the current size, so that a server that picks another size isn't asked again
    if (isQuitting() || !resizesDesktop() || size.isEmpty() || size == m_requestedDesktopSize) {
        return;
    }
    m_requestedDesktopSize = size;
    m_vncThread->resizeDesktop(size);
}

void VncConnection::setCut(const QString &text)
{
    if (isQuitting()) {
        return;
    }
    QMimeData *data = new QMimeData;
    data->setText(text);
    remoteClipboardChanged(data);
}

void VncConnection::sendMouseEvent(QMouseEvent *e)
{
    if (!m_vncThread) {
        return;
    }
    m_ignoreCursorMoves.setRemainingTime(1000);
    if (e->type() != QEvent::MouseMove) {
        if ((e->type() == QEvent::MouseButtonPress) || (e->type() == QEvent::MouseButtonDblClick)) {
            if (e->button() & Qt::LeftButton) {
                m_buttonMask |= 0x01;
            }
            if (e->button() & Qt::MiddleButton) {
                m_buttonMask |= 0x02;
            }
            if (e->button() & Qt::RightButton) {
                m_buttonMask |= 0x04;
            }
            if (e->button() & Qt::ExtraButton1) {
                m_buttonMask |= 0x80;
            }
        } else if (e->type() == QEvent::MouseButtonRelease) {
            if (e->button() & Qt::LeftButton) {
                m_buttonMask &= 0xfe;
            }
            if (e->button() & Qt::MiddleButton) {
                m_buttonMask &= 0xfd;
            }
            if (e->button() & Qt::RightButton) {
                m_buttonMask &= 0xfb;
            }
            if (e->button() & Qt::ExtraButton1) {
                m_buttonMask &= ~0x80;
            }
        }
    }

    const QPoint position = e->position().toPoint();
    m_vncThread->mouseEvent(position.x(), position.y(), m_buttonMask);
}

void VncConnection::sendWheelEvent(QWheelEvent *event)
{
    if (!m_vncThread) {
        return;
    }
    m_ignoreCursorMoves.setRemainingTime(1000);
    const auto delta = event->angleDelta();
    // Reset accumulation if direction changed
    const int accV = (delta.y() < 0) == (m_wheelRemainderV < 0) ? m_wheelRemainderV : 0;
    const int accH = (delta.x() < 0) == (m_wheelRemainderH < 0) ? m_wheelRemainderH : 0;
    // A wheel tick is 15° or 120 eights of a degree
    const int verTicks = (delta.y() + accV) / 120;
    const int horTicks = (delta.x() + accH) / 120;
    m_wheelRemainderV = (delta.y() + accV) % 120;
    m_wheelRemainderH = (delta.x() + accH) % 120;

    const QPoint position = event->position().toPoint();
    const int x = position.x();
    const int y = position.y();

    // Fast movement might generate more than one tick, loop for each axis.
    // Each tick is sent m_scrollMultiplier times, as some servers (e.g. macOS
    // Screen Sharing) scroll very little per RFB wheel event.
    int eb = verTicks < 0 ? 0x10 : 0x08;
    for (int i = 0; i < std::abs(verTicks) * m_scrollMultiplier; i++) {
        m_vncThread->mouseEvent(x, y, eb | m_buttonMask);
        m_vncThread->mouseEvent(x, y, m_buttonMask);
    }

    eb = horTicks < 0 ? 0x40 : 0x20;
    for (int i = 0; i < std::abs(horTicks) * m_scrollMultiplier; i++) {
        m_vncThread->mouseEvent(x, y, eb | m_buttonMask);
        m_vncThread->mouseEvent(x, y, m_buttonMask);
    }
}

void VncConnection::handleKeyEvent(QKeyEvent *e)
{
    // strip away autorepeating KeyRelease; see bug #206598
    if (e->isAutoRepeat() && (e->type() == QEvent::KeyRelease)) {
        return;
    }

    // parts of this code are based on https://github.com/veyon/veyon/blob/master/core/src/VncView.cpp
    rfbKeySym k = e->nativeVirtualKey();

    // we do not handle Key_Backtab separately as the Shift-modifier
    // is already enabled
    if (e->key() == Qt::Key_Backtab) {
        k = XK_Tab;
    }

    const bool pressed = (e->type() == QEvent::KeyPress);
    const quint32 scanCode = e->nativeScanCode();
    quint32 keycode = 0;
    if (pressed) {
        // Only physical keys go as scan codes; typed text and key combinations go as keysyms, which work on any layout
        keycode = e->spontaneous() ? qemuKeycode(scanCode) : 0;
        if (scanCode) {
            m_pressedKeys.insert(scanCode, {k, keycode});
        }
    } else if (const auto it = m_pressedKeys.constFind(scanCode); it != m_pressedKeys.cend()) {
        // The keysym can change if a modifier is released first
        k = it->keysym;
        keycode = it->keycode;
        m_pressedKeys.erase(it);
    }

    if (k && m_vncThread) {
        m_vncThread->keyEvent(k, keycode, pressed);
    }
}

bool VncConnection::typeCharacter(char32_t character)
{
    // Other characters go as their keysym; the server maps them to its layout
    if (RemoteConnection::typeCharacter(character)) {
        return true;
    }
    if (!QChar::isPrint(character) || !m_vncThread) {
        return false;
    }

    // Latin-1 keysyms match the code point, the rest are offset Unicode keysyms
    const rfbKeySym keysym = character < 0x100 ? character : 0x01000000 | character;
    m_vncThread->keyEvent(keysym, 0, true);
    m_vncThread->keyEvent(keysym, 0, false);
    return true;
}

void VncConnection::handleLocalClipboardChanged(const QMimeData *data)
{
    if (m_hostSettings->dontCopyPasswords()) {
        if (data->hasFormat(QStringLiteral("x-kde-passwordManagerHint"))) {
            qCDebug(KRDC) << "VNC clipboard data hasFormat x-kde-passwordManagerHint -- ignoring";
            return;
        }
    }

    // TODO: VNC backend doesn't support other formats like  hasImage(), hasHtml()
    if (data->hasText() && m_vncThread) {
        const QString text = data->text();
        m_vncThread->clientCut(text);
    }
}
