/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2021 Rafał Lalik <rafallalik@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "vncview.h"
#include "evdev_to_xtkbd.h"
#include "krdc_debug.h"

#include <cmath>

#include <QApplication>
#include <QCursor>
#include <QImage>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QScrollArea>
#include <QTimer>

#include "settings.h"
#include <KActionCollection>
#include <KLocalizedString>
#include <KMainWindow>
#include <KPasswordDialog>
#include <KXMLGUIClient>

// Definition of key modifier mask constants
#define KMOD_Alt_R 0x01
#define KMOD_Alt_L 0x02
#define KMOD_Meta_L 0x04
#define KMOD_Control_L 0x08
#define KMOD_Shift_L 0x10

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

VncView::VncView(QWidget *parent, const QUrl &url, KConfigGroup configGroup)
    : RemoteView(parent)
    , m_vncThread(new VncClientThread)
    , m_initDone(false)
    , m_buttonMask(0)
    , m_quitFlag(false)
    , m_firstPasswordTry(true)
    , m_horizontalFactor(1.0)
    , m_verticalFactor(1.0)
    , m_desktopResizeTimer(new QTimer(this))
    , m_wheelRemainderV(0)
    , m_wheelRemainderH(0)
    , m_scrollMultiplier(1)
    , m_forceLocalCursor(false)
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

    // Queued calls posted before disconnect() still arrive after quitting; slots guard on m_quitFlag.
    connect(m_vncThread, &VncClientThread::imageUpdated, this, &VncView::updateImage);
    connect(m_vncThread, &VncClientThread::gotCut, this, &VncView::setCut);
    connect(m_vncThread, &VncClientThread::passwordRequest, this, &VncView::requestPassword);
    connect(m_vncThread, &VncClientThread::outputErrorMessage, this, &VncView::outputErrorMessage);
    connect(m_vncThread, &VncClientThread::clientConnected, this, [this]() {
        if (m_quitFlag) {
            return;
        }
        if (status() >= Connecting && status() < Preparing) {
            // The handshake is done; the view becomes Connected on the first framebuffer update.
            setStatus(Preparing);
        }
    });
    connect(m_vncThread, &VncClientThread::gotCursor, this, [this](const QImage &image, const QPoint &hotspot) {
        if (m_quitFlag) {
            return;
        }
        m_hasRemoteCursor = true;
        setCursor(QCursor(QPixmap::fromImage(image), hotspot.x(), hotspot.y()));
    });

    connect(m_vncThread, &VncClientThread::desktopResizable, this, [this]() {
        if (m_quitFlag) {
            return;
        }
        m_requestedDesktopSize = m_framebufferSize;
        requestDesktopSize();
    });

    // Wait until the user stops dragging
    m_desktopResizeTimer->setSingleShot(true);
    m_desktopResizeTimer->setInterval(500);
    connect(m_desktopResizeTimer, &QTimer::timeout, this, &VncView::requestDesktopSize);

    m_hostSettings = std::make_unique<VncHostSettings>(configGroup);
}

VncView::~VncView()
{
    if (!m_quitFlag) {
        startQuitting();
    }
}

QSize VncView::framebufferSize()
{
    if (m_framebufferSize.isEmpty()) {
        return QSize();
    }
    return m_framebufferSize / devicePixelRatioF();
}

QSize VncView::sizeHint() const
{
    return size();
}

QSize VncView::minimumSizeHint() const
{
    return size();
}

void VncView::scaleResize(int w, int h)
{
    RemoteView::scaleResize(w, h);

    qCDebug(KRDC) << w << h;
    m_desktopResizeTimer->start();
    if (m_scale && w > 0 && h > 0 && !m_framebufferSize.isEmpty()) {
        const QSize frameSize = m_framebufferSize / devicePixelRatioF();
        if (frameSize.isEmpty()) {
            return;
        }

        m_verticalFactor = static_cast<qreal>(h) / frameSize.height();
        m_horizontalFactor = static_cast<qreal>(w) / frameSize.width();

        if (Settings::keepAspectRatio()) {
            m_verticalFactor = m_horizontalFactor = qMin(m_verticalFactor, m_horizontalFactor);
        }

        const qreal newW = frameSize.width() * m_horizontalFactor;
        const qreal newH = frameSize.height() * m_verticalFactor;
        setMaximumSize(newW, newH); // This is a hack to force Qt to center the view in the scroll area
        resize(newW, newH);
    }
}

bool VncView::resizesDesktop() const
{
    return m_requestedDesktopSize.isValid() && m_hostSettings->resizeDesktop() && !viewOnly();
}

void VncView::requestDesktopSize()
{
    // A tab gets its size when it is shown
    if (m_quitFlag || !resizesDesktop() || !isVisible()) {
        return;
    }
    const auto *scrollArea = parentWidget() ? qobject_cast<QScrollArea *>(parentWidget()->parentWidget()) : nullptr;
    if (!scrollArea) {
        return;
    }
    // Compared with the last request, not the current size, so that a server that picks another size isn't asked again
    const QSize size = scrollArea->maximumViewportSize() * devicePixelRatioF();
    if (size.isEmpty() || size == m_requestedDesktopSize) {
        return;
    }
    m_requestedDesktopSize = size;
    m_vncThread->resizeDesktop(size);
}

void VncView::setViewOnly(bool viewOnly)
{
    RemoteView::setViewOnly(viewOnly);
    requestDesktopSize();
}

void VncView::updateConfiguration()
{
    RemoteView::updateConfiguration();

    m_scrollMultiplier = m_hostSettings->scrollMultiplier();

    if (m_vncThread) {
        m_vncThread->updateQualitySettings(m_hostSettings->effectiveQualitySettings());
    }
    requestDesktopSize();

    if (m_initDone && parentWidget() && (!window() || !window()->isFullScreen())) {
        const bool wantScale = m_hostSettings->windowedScale();
        if (wantScale != m_scale) {
            enableScaling(wantScale);
            return;
        }
    }

    if (parentWidget()) {
        // Update the scaling mode in case KeepAspectRatio changed
        scaleResize(parentWidget()->width(), parentWidget()->height());
    }
}

void VncView::startQuittingConnection()
{
    // Already quit. No need to clean up again and also avoid triggering
    // `disconnected` signal below.
    if (m_quitFlag) {
        return;
    }

    qCDebug(KRDC) << "about to quit";

    setStatus(Disconnecting);

    m_quitFlag = true;

    if (m_passwordDialog) {
        m_passwordDialog->close();
    }
    m_password.clear();

    unpressModifiers();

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

bool VncView::isQuitting() const
{
    return m_quitFlag;
}

bool VncView::startConnection()
{
    if (!m_vncThread) {
        return false; // the client thread was released by startQuitting()
    }

    m_vncThread->setHost(m_host);
    const VncQualityPreset preset = m_hostSettings->qualityPreset();
    m_vncThread->setQualitySettings(m_hostSettings->resolvedColorDepth(), m_hostSettings->effectiveQualitySettings());
    m_scrollMultiplier = m_hostSettings->scrollMultiplier();

    // set local cursor on by default because low quality mostly means slow internet connection
    if (preset == VncQualityPreset::Low) {
        showLocalCursor(RemoteView::CursorOn);
        // KRDC does always just have one main window, so at(0) is safe
        KXMLGUIClient *mainWindow = dynamic_cast<KXMLGUIClient *>(KMainWindow::memberList().at(0));
        if (mainWindow) {
            mainWindow->actionCollection()->action(QLatin1String("show_local_cursor"))->setChecked(true);
        }
    }

    setStatus(Connecting);

    m_vncThread->setPort(m_port);
    m_vncThread->start();
    return true;
}

bool VncView::supportsScaling() const
{
    return true;
}

bool VncView::supportsLocalCursor() const
{
    return true;
}

bool VncView::supportsViewOnly() const
{
    return true;
}

bool VncView::supportsClipboardSharing() const
{
    return true;
}

qreal VncView::currentZoom() const
{
    return m_horizontalFactor;
}

void VncView::requestPassword(bool includingUsername)
{
    if (m_quitFlag || !m_vncThread) {
        return;
    }
    qCDebug(KRDC) << "request password";
    m_savePassword = false;
    m_password.clear();

    setStatus(Authenticating);

    // just try to get the password from the wallet the first time, otherwise it will loop (see issue #226283)
    if (!m_firstPasswordTry) {
        askForPassword(includingUsername);
        return;
    }
    readWalletPassword([this, includingUsername](const QString &walletPassword) {
        const QString password = walletPassword.isNull() ? m_url.password() : walletPassword;
        if (password.isNull()) {
            askForPassword(includingUsername);
            return;
        }
        m_firstPasswordTry = false;
        m_username = m_url.userName();
        m_password = password;
        m_vncThread->provideCredentials(m_password, m_username);
    });
}

void VncView::askForPassword(bool includingUsername)
{
    const QString urlUsername = m_firstPasswordTry ? m_url.userName() : QString();
    auto *dialog = new KPasswordDialog(this,
                                       (includingUsername ? KPasswordDialog::ShowUsernameLine : KPasswordDialog::NoFlags)
                                           | (passwordStorageEnabled() ? KPasswordDialog::ShowKeepPassword : KPasswordDialog::NoFlags));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    m_passwordDialog = dialog;
    initializePasswordDialog(*dialog);
    dialog->setPrompt(m_firstPasswordTry ? i18n("Access to the system requires a password.") : i18n("Authentication failed. Please try again."));
    if (includingUsername) {
        dialog->setUsername(m_url.userName());
    }
    connect(dialog, &QDialog::finished, this, [this, dialog, includingUsername, urlUsername](int result) {
        if (m_quitFlag || !m_vncThread) {
            return;
        }
        if (result == KPasswordDialog::Accepted) {
            m_firstPasswordTry = false;
            m_savePassword = acceptPasswordDialog(*dialog);
            m_password = dialog->password();
            m_username = includingUsername ? dialog->username() : urlUsername;
            m_vncThread->provideCredentials(m_password, m_username);
        } else {
            qCDebug(KRDC) << "password dialog not accepted";
            m_vncThread->cancelCredentials();
            setCanceledByUser();
            startQuitting();
        }
    });
    dialog->open();
}

void VncView::outputErrorMessage(VncClientThread::FailureReason reason, const QString &details)
{
    if (m_quitFlag) {
        return;
    }

    using Reason = VncClientThread::FailureReason;

    qCritical(KRDC) << reason << details;

    if (reason == Reason::AppleCompatibility) {
        setCursor(localDefaultCursor());
        m_forceLocalCursor = true;
        return;
    }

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
    case Reason::AppleCompatibility:
        Q_UNREACHABLE();
    }

    // Report first: quitting emits disconnected().
    reportError(error);
    startQuitting();
}

HostSettings *VncView::hostSettings()
{
    return m_hostSettings.get();
}

bool VncView::updateFramebufferSize()
{
    if (m_framebufferSize.isEmpty()) {
        return false;
    }

    const QSize frameSize = m_framebufferSize / devicePixelRatioF();
    if (frameSize == m_frameSize) {
        return false;
    }

    // Only on resolution or DPR changes; the view size also depends on the zoom.
    m_frameSize = frameSize;
    qCDebug(KRDC) << "Updating framebuffer size";
    if (m_scale) {
        setMaximumSize(QSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX));
        if (parentWidget()) {
            scaleResize(parentWidget()->width(), parentWidget()->height());
        }
    } else {
        qCDebug(KRDC) << "Resizing: " << m_framebufferSize.width() << m_framebufferSize.height();
        applyZoom();
        // The window and the desktop must not both follow each other
        if (!resizesDesktop()) {
            Q_EMIT framebufferSizeChanged(width(), height());
        }
    }
    return true;
}

void VncView::updateImage()
{
    if (m_quitFlag || !m_vncThread) {
        return;
    }

    const VncClientThread::FrameUpdate frameUpdate = m_vncThread->takePendingUpdate();
    if (frameUpdate.size.isEmpty()) {
        return;
    }

    m_framebufferSize = frameUpdate.size;

    if (!m_initDone) {
        // Setting the same name again could change its encoding, and so the address that settings are saved under
        if (!m_username.isEmpty() && m_username != m_url.userName()) {
            m_url.setUserName(m_username);
        }
        setAttribute(Qt::WA_StaticContents);
        setAttribute(Qt::WA_OpaquePaintEvent);

        if (!m_hasRemoteCursor) {
            setCursor(((m_localCursorState == CursorOn) || m_forceLocalCursor) ? localDefaultCursor() : Qt::BlankCursor);
        }

        setFocusPolicy(Qt::WheelFocus);
        setStatus(Connected);
        Q_EMIT connected();

        m_initDone = true;
    }

    if (m_savePassword) {
        m_savePassword = false;
        saveWalletPassword(m_password);
    }
    m_password.clear();

    if (updateFramebufferSize()) {
        update();
    } else {
        const qreal dpr = devicePixelRatioF();
        const qreal sx = m_horizontalFactor / dpr;
        const qreal sy = m_verticalFactor / dpr;
        QRegion widgetRegion;
        for (const QRect &r : frameUpdate.dirtyRegion) {
            widgetRegion += QRectF(r.x() * sx, r.y() * sy, r.width() * sx, r.height() * sy).toAlignedRect().adjusted(-1, -1, 1, 1);
        }
        update(widgetRegion);
    }
}

void VncView::showLocalCursor(LocalCursorState state)
{
    RemoteView::showLocalCursor(state);
    m_hasRemoteCursor = false;

    if (state == CursorOn) {
        // show local cursor, hide remote one
        setCursor(localDefaultCursor());
    } else {
        // hide local cursor, show remote one
        setCursor(Qt::BlankCursor);
    }
    if (m_vncThread) {
        m_vncThread->setShowLocalCursor(state == CursorOn);
    }
}

void VncView::enableScaling(bool scale)
{
    RemoteView::enableScaling(scale);

    if (scale) {
        setMaximumSize(QSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX));
        setMinimumSize(1, 1);
        if (parentWidget()) {
            scaleResize(parentWidget()->width(), parentWidget()->height());
        }
    } else {
        applyZoom();
    }
}

void VncView::applyZoom()
{
    m_verticalFactor = m_zoom;
    m_horizontalFactor = m_zoom;

    if (m_framebufferSize.isEmpty()) {
        return;
    }

    const QSize size = (QSizeF(m_framebufferSize / devicePixelRatioF()) * m_zoom).toSize();
    setMaximumSize(size); // This is a hack to force Qt to center the view in the scroll area
    setMinimumSize(size);
    resize(size);
}

void VncView::setCut(const QString &text)
{
    if (m_quitFlag) {
        return;
    }
    QMimeData *data = new QMimeData;
    data->setText(text);
    remoteClipboardChanged(data);
}

void VncView::paintEvent(QPaintEvent *event)
{
    if (!m_vncThread || m_quitFlag || m_horizontalFactor <= 0.0 || m_verticalFactor <= 0.0) {
        RemoteView::paintEvent(event);
        return;
    }

    bool painted = false;
    m_vncThread->withImage([&](const QImage &frame) {
        if (frame.isNull() || frame.format() == QImage::Format_Invalid) {
            return;
        }

        event->accept();

        QPainter painter(this);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);

        const qreal dpr = devicePixelRatioF();
        const qreal invX = dpr / m_horizontalFactor;
        const qreal invY = dpr / m_verticalFactor;
        for (const QRect &rect : event->region()) {
            const QRectF dstRect = rect;
            const QRectF srcRect(dstRect.x() * invX, dstRect.y() * invY, dstRect.width() * invX, dstRect.height() * invY);
            painter.drawImage(dstRect, frame, srcRect);
        }
        painted = true;
    });

    if (!painted) {
        qCDebug(KRDC) << "no valid image to paint";
    }

    RemoteView::paintEvent(event);
}

void VncView::resizeEvent(QResizeEvent *event)
{
    RemoteView::resizeEvent(event);
    update();
}

void VncView::showEvent(QShowEvent *event)
{
    RemoteView::showEvent(event);
    m_desktopResizeTimer->start();
}

void VncView::handleMouseEvent(QMouseEvent *e)
{
    if (!m_vncThread) {
        return;
    }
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

    const auto dpr = devicePixelRatioF();
    QPointF screenPos = e->globalPosition();
    // We need to restore mouse position in device coordinates.
    // QMouseEvent::localPos() can be rounded (bug in Qt), but QMouseEvent::screenPos() is not.
    QPointF pos = (e->pos() + (screenPos - screenPos.toPoint())) * dpr;
    // The framebuffer pixel under the pointer; the epsilon stops exact pixel positions rounding down.
    const int x = std::floor(pos.x() / m_horizontalFactor + 1e-6);
    const int y = std::floor(pos.y() / m_verticalFactor + 1e-6);
    m_vncThread->mouseEvent(x, y, m_buttonMask);
}

void VncView::handleWheelEvent(QWheelEvent *event)
{
    if (!m_vncThread) {
        return;
    }
    const auto delta = event->angleDelta();
    // Reset accumulation if direction changed
    const int accV = (delta.y() < 0) == (m_wheelRemainderV < 0) ? m_wheelRemainderV : 0;
    const int accH = (delta.x() < 0) == (m_wheelRemainderH < 0) ? m_wheelRemainderH : 0;
    // A wheel tick is 15° or 120 eights of a degree
    const int verTicks = (delta.y() + accV) / 120;
    const int horTicks = (delta.x() + accH) / 120;
    m_wheelRemainderV = (delta.y() + accV) % 120;
    m_wheelRemainderH = (delta.x() + accH) % 120;

    const auto dpr = devicePixelRatioF();
    // We need to restore mouse position in device coordinates.
    const QPointF pos = event->position() * dpr;

    const int x = std::floor(pos.x() / m_horizontalFactor + 1e-6);
    const int y = std::floor(pos.y() / m_verticalFactor + 1e-6);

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

    event->accept();
}

void VncView::handleKeyEvent(QKeyEvent *e)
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

bool VncView::typeCharacter(char32_t character)
{
    // Other characters go as their keysym; the server maps them to its layout
    if (RemoteView::typeCharacter(character)) {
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

void VncView::handleLocalClipboardChanged(const QMimeData *data)
{
    if (m_hostSettings->dontCopyPasswords()) {
        if (data->hasFormat(QLatin1String("x-kde-passwordManagerHint"))) {
            qCDebug(KRDC) << "VncView::clipboardDataChanged data hasFormat x-kde-passwordManagerHint -- ignoring";
            return;
        }
    }

    // TODO: VNC backend doesn't support other formats like  hasImage(), hasHtml()
    if (data->hasText() && m_vncThread) {
        const QString text = data->text();
        m_vncThread->clientCut(text);
    }
}

void VncView::handleDevicePixelRatioChange()
{
    m_desktopResizeTimer->start();
    if (updateFramebufferSize()) {
        update();
    }
}
