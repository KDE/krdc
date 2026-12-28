/*
    SPDX-FileCopyrightText: 2002 Arend van Beelen jr. <arend@auton.nl>
    SPDX-FileCopyrightText: 2007-2012 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2012 AceLan Kao <acelan@acelan.idv.tw>
    SPDX-FileCopyrighttext: 2026 Kai Uwe Broulik <kde@broulik.de>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "rdpview.h"

#include "krdc_debug.h"
#include "rdpconnection.h"
#include "rdpmonitorview.h"
#include "remotecursor.h"

#include <algorithm>

#include <KLocalizedString>
#include <KMessageDialog>
#include <KNotification>

#include <QApplication>
#include <QDialogButtonBox>
#include <QEvent>
#include <QLabel>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QTimer>
#include <QTouchEvent>
#include <QVBoxLayout>

RdpView::RdpView(RdpConnection *connection, QWidget *parent)
    : RemoteView(connection, parent)
    , m_rdpConnection(connection)
{
    setAttribute(Qt::WA_AcceptTouchEvents, true);
    connect(connection, &RdpConnection::sessionStarted, this, &RdpView::handleSessionStarted);
    connect(connection, &RdpConnection::cursorPositionChanged, this, &RdpView::setRemoteCursorPosition);
    connect(connection, &RdpConnection::certificateConfirmationRequested, this, &RdpView::confirmCertificate);
    connect(connection, &RdpConnection::gatewayConsentRequested, this, &RdpView::askForGatewayConsent);
    connect(connection, &RdpConnection::gatewayMessageReceived, this, &RdpView::showGatewayMessage);
    connect(connection, &RdpConnection::quitting, this, &RdpView::destroyMonitorWindows);
}

RdpView::~RdpView()
{
    destroyMonitorWindows();
}

QRect RdpView::remoteRect() const
{
    return m_fullscreenMonitorRect.isEmpty() ? QRect(QPoint(0, 0), m_rdpConnection->framebufferSize()) : m_fullscreenMonitorRect;
}

void RdpView::handleSessionStarted()
{
    // Lets Qt compose dead keys, see inputMethodEvent()
    setAttribute(Qt::WA_InputMethodEnabled, m_rdpConnection->sendsText());
    setInputMethodHints(Qt::ImhSensitiveData | Qt::ImhNoPredictiveText);

    if (m_rdpConnection->hostSettings()->resolution() != RdpHostSettings::Resolution::AllScreens) {
        return;
    }

    m_primaryScreen = nullptr;
    const auto screens = QGuiApplication::screens();
    const auto monitors = m_rdpConnection->monitors();
    for (const auto &monitor : monitors) {
        if (monitor.primary && monitor.id >= 0 && monitor.id < screens.size()) {
            m_primaryScreen = screens.at(monitor.id);
            break;
        }
    }
    Q_EMIT fullScreenRequested(m_primaryScreen);

    // The main window may already have entered full screen while
    // the connection was being established. In that case the
    // monitor geometry was not available to switchFullscreen().
    if (window()->isFullScreen() && m_fullscreenMonitorRect.isEmpty()) {
        switchFullscreen(true);
    }
}

void RdpView::handleFramebufferResized()
{
    resize(sizeHint());
    qCDebug(KRDC) << "freerdp resized rdp view" << sizeHint();
    if (m_rdpConnection->hostSettings()->resolution() != RdpHostSettings::Resolution::MatchWindow
        && m_rdpConnection->hostSettings()->resolution() != RdpHostSettings::Resolution::FixedWindow) {
        Q_EMIT framebufferSizeChanged(width(), height());
    }
}

void RdpView::scaleResize(int w, int h)
{
    // handle window resizes
    resize(sizeHint());

    // Zoom only changes the displayed size, the resolution follows the window
    m_rdpConnection->requestResize(QSize(w, h) * m_rdpConnection->outputScale());
}

QSize RdpView::sizeHint() const
{
    const QSize remoteSize = remoteRect().size();
    if (remoteSize.isEmpty()) {
        return QSize{};
    }

    // when parent is resized and scaling is enabled, resize the view, preserving aspect ratio
    if (scaling() && parentWidget()) {
        return remoteSize.scaled(parentWidget()->size(), Qt::KeepAspectRatio);
    }

    return remoteSize * (zoomFactor() / m_rdpConnection->outputScale());
}

void RdpView::confirmCertificate(const QString &title, const QString &question, const QString &details)
{
    auto *dialog = new KMessageDialog(KMessageDialog::WarningContinueCancel, question, this);
    dialog->setCaption(title);
    dialog->setIcon(QIcon::fromTheme(QStringLiteral("view-certficate")));
    dialog->setDetails(details);
    dialog->setDontAskAgainText(i18nc("@label", "Remember this certificate"));
    dialog->setButtons(KStandardGuiItem::cont(), KGuiItem(), KStandardGuiItem::cancel());

    openPrompt(dialog, [this, dialog](int result) {
        if (result == KMessageDialog::PrimaryAction) {
            m_rdpConnection->acceptCertificate(dialog->isDontAskAgainChecked());
        } else {
            m_rdpConnection->cancel();
        }
    });
}

void RdpView::askForGatewayConsent(const QString &message)
{
    auto *dialog = new QDialog(this);
    dialog->setWindowTitle(i18nc("@title:window", "Message From Gateway"));

    auto *heading = new QLabel(i18nc("@label %1 is a server address",
                                     "To connect through the gateway %1, you have to accept this message:",
                                     m_rdpConnection->hostSettings()->gatewayServer()));
    heading->setTextFormat(Qt::PlainText);
    heading->setWordWrap(true);
    auto *text = new QPlainTextEdit(message);
    text->setReadOnly(true);
    auto *buttons = new QDialogButtonBox;
    buttons->addButton(i18nc("@action:button accept the terms of a gateway", "&Accept"), QDialogButtonBox::AcceptRole);
    // The default, as Return may still be meant for the password dialog.
    buttons->addButton(i18nc("@action:button decline the terms of a gateway", "&Decline"), QDialogButtonBox::RejectRole)->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);

    auto *layout = new QVBoxLayout(dialog);
    layout->addWidget(heading);
    layout->addWidget(text);
    layout->addWidget(buttons);
    dialog->resize(text->fontMetrics().averageCharWidth() * 80, dialog->sizeHint().height());

    openPrompt(dialog, [this](int result) {
        if (result == QDialog::Accepted) {
            m_rdpConnection->acceptGatewayConsent();
        } else {
            m_rdpConnection->cancel();
        }
    });
}

void RdpView::showGatewayMessage(const QString &message)
{
    const QString text = message.toHtmlEscaped(); // Notifications can have markup
    if (m_gatewayNotification) {
        // Updates are delayed until messages stop coming, so many of them do no harm.
        m_gatewayNotification->setText(text);
        return;
    }
    m_gatewayNotification =
        KNotification::event(QStringLiteral("gatewayMessage"),
                             i18nc("@title %1 is a server address", "Message from gateway %1", m_rdpConnection->hostSettings()->gatewayServer()),
                             text,
                             QStringLiteral("krdc"),
                             KNotification::CloseOnTimeout,
                             QStringLiteral("krdc"));
}

QPixmap RdpView::takeScreenshot()
{
    QPixmap screenshot;
    m_rdpConnection->withFramebuffer([&screenshot](const QImage &framebuffer) {
        screenshot = QPixmap::fromImage(framebuffer);
    });
    return screenshot;
}

void RdpView::showLocalCursor(LocalCursorState state)
{
    const QRect paintedBefore = remoteCursorRect().toAlignedRect();

    RemoteView::showLocalCursor(state);

    for (QWidget *window : std::as_const(m_monitorWindows)) {
        if (auto *monitorView = window->findChild<RdpMonitorView *>()) {
            monitorView->showLocalCursor(state == CursorOn);
        }
    }

    if (state == CursorOn) {
        // show local cursor, hide remote one
        setCursor(localDefaultCursor());
    } else {
        // hide local cursor, show remote one
        updateRemoteCursor();
    }

    update(paintedBefore | remoteCursorRect().toAlignedRect());
}

void RdpView::setRemoteCursor(const QCursor &cursor)
{
    const QRect paintedBefore = remoteCursorRect().toAlignedRect();

    m_remoteCursor = cursor;
    if (localCursorState() != CursorOn) {
        updateRemoteCursor();
        update(paintedBefore | remoteCursorRect().toAlignedRect());
    }
}

void RdpView::setRemoteCursorPosition(QPoint position)
{
    // A position is one the server moved its cursor to: a server reports those
    // and not the pointer's movement here.
    if (m_remoteCursorPosition == position) {
        return;
    }

    const QRect paintedBefore = remoteCursorRect().toAlignedRect();
    const bool firstPosition = !m_remoteCursorPosition;
    m_remoteCursorPosition = position;
    updateMonitorViewCursors();

    if (localCursorState() != CursorOn) {
        if (firstPosition) {
            // The cursor is painted until the pointer is next used here, the
            // local one makes way.
            updateRemoteCursor();
        }
        // Where the cursor was and where it is now, not the whole view
        update(paintedBefore | remoteCursorRect().toAlignedRect());
    }
}

qreal RdpView::cursorScaleForView(qreal viewScale) const
{
    switch (m_rdpConnection->hostSettings()->cursorScaleFactor()) {
    case RdpHostSettings::CursorScaleFactor::DoNotScale:
        return 1.0;
    case RdpHostSettings::CursorScaleFactor::Custom:
        return viewScale * (m_rdpConnection->hostSettings()->cursorScaleFactorCustom() / 100.0);
    case RdpHostSettings::CursorScaleFactor::Auto:
    default:
        return viewScale;
    }
}

void RdpView::updateConfiguration()
{
    RemoteView::updateConfiguration();
    if (localCursorState() != CursorOn) {
        if (!m_rdpConnection->viewOnly()) {
            updateRemoteCursor();
        }
        update(m_paintedCursorRect | remoteCursorRect().toAlignedRect());
    }
    for (QWidget *window : std::as_const(m_monitorWindows)) {
        if (auto *monitorView = window->findChild<RdpMonitorView *>()) {
            monitorView->refreshCursor();
        }
    }
}

void RdpView::updateRemoteCursor()
{
    // When the server has moved its cursor and told where it is, the cursor is
    // painted there, see paintEvent(). Otherwise, and for a cursor that is no
    // image, the local cursor has the remote cursor's shape.
    if (m_remoteCursorPosition && localCursorState() != CursorOn && !m_remoteCursor.pixmap().isNull()) {
        setCursor(Qt::BlankCursor);
        return;
    }

    const QSize remoteSize = remoteRect().size();
    if (remoteSize.isEmpty()) {
        setCursor(m_remoteCursor);
        return;
    }

    const qreal sx = width() / static_cast<qreal>(remoteSize.width());
    const qreal sy = height() / static_cast<qreal>(remoteSize.height());
    setCursor(scaledRemoteCursor(m_remoteCursor, cursorScaleForView(qMin(sx, sy)), devicePixelRatioF()));
}

QRectF RdpView::remoteCursorRect() const
{
    if (localCursorState() == CursorOn || !m_remoteCursorPosition) {
        return {};
    }

    const QRect remote = remoteRect();
    const QSize viewSize = size();
    if (remote.isEmpty() || viewSize.isEmpty()) {
        return {};
    }
    const qreal sx = viewSize.width() / static_cast<qreal>(remote.width());
    const qreal sy = viewSize.height() / static_cast<qreal>(remote.height());
    return remoteCursorRectInView(m_remoteCursor, *m_remoteCursorPosition, remote, viewSize, cursorScaleForView(qMin(sx, sy)));
}

bool RdpView::scaling() const
{
    return m_rdpConnection->hostSettings()->scaleToSize();
}

void RdpView::enableScaling(bool scale)
{
    m_rdpConnection->hostSettings()->setScaleToSize(scale);
    qCDebug(KRDC) << "Scaling changed" << scale;
    resize(sizeHint());
    update();
}

qreal RdpView::currentZoom() const
{
    const QSize remoteSize = remoteRect().size();
    return remoteSize.isEmpty() ? 1.0 : width() * m_rdpConnection->outputScale() / remoteSize.width();
}

void RdpView::switchFullscreen(bool on)
{
    if (m_rdpConnection->hostSettings()->resolution() != RdpHostSettings::Resolution::AllScreens) {
        RemoteView::switchFullscreen(on);
        return;
    }

    if (on) {
        m_fullscreenMonitorRect = primaryMonitorRect();
        if (m_monitorWindows.isEmpty()) {
            createMonitorWindows();
        }
    } else {
        destroyMonitorWindows();
        m_fullscreenMonitorRect = {};
    }

    resize(sizeHint());
    update();

    // Recreate shortcut inhibition and keyboard grab only after the target
    // top-level window has changed.
    RemoteView::switchFullscreen(on);
}

void RdpView::setFullscreenMinimized(bool minimized)
{
    if (m_monitorWindowsMinimized == minimized) {
        return;
    }

    // Update this before changing the windows: showFullScreen() generates a
    // WindowStateChange for every monitor and those events must not trigger
    // another group restore.
    m_monitorWindowsMinimized = minimized;
    if (!minimized && m_rdpConnection->hostSettings()->resolution() == RdpHostSettings::Resolution::AllScreens) {
        Q_EMIT fullScreenRequested(m_primaryScreen);
    }
    for (QWidget *window : std::as_const(m_monitorWindows)) {
        if (minimized) {
            window->showMinimized();
        } else {
            showMonitorWindowFullScreen(window);
        }
    }
}

void RdpView::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (localCursorState() != CursorOn) {
        updateRemoteCursor();
    }
}

void RdpView::handleDevicePixelRatioChange()
{
    if (localCursorState() != CursorOn) {
        updateRemoteCursor();
    }
}

void RdpView::paintEvent(QPaintEvent *event)
{
    m_rdpConnection->withFramebuffer([this, event](const QImage &framebuffer) {
        QPainter painter(this);
        painter.setClipRect(event->rect());

        if (!m_fullscreenMonitorRect.isEmpty()) {
            const QRect sourceRect = m_fullscreenMonitorRect.intersected(framebuffer.rect());
            if (!sourceRect.isEmpty()) {
                painter.drawImage(rect(), framebuffer, sourceRect);
            }
        } else if (scaling() || !qFuzzyCompare(zoomFactor(), 1.0)) {
            // Scale while drawing, so only the repainted area is processed
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
            painter.drawImage(QRectF(rect()), framebuffer, QRectF(framebuffer.rect()));
        } else {
            // Not QImage::setDevicePixelRatio(), which would copy the whole framebuffer
            const QSizeF size = QSizeF(framebuffer.size()) / m_rdpConnection->outputScale();
            painter.drawImage(QRectF(QPointF(), size), framebuffer, QRectF(framebuffer.rect()));
        }

        const QRectF cursorRect = remoteCursorRect();
        paintRemoteCursor(painter, m_remoteCursor, cursorRect);
        m_paintedCursorRect = cursorRect.toAlignedRect();
    });
}

// Characters composed with dead keys, the Compose key or an input method
void RdpView::inputMethodEvent(QInputMethodEvent *event)
{
    m_rdpConnection->sendComposedText(event->commitString());
    event->accept();
}

void RdpView::localPointerUsed()
{
    if (!m_remoteCursorPosition) {
        return;
    }

    // The remote cursor is about to be where the local one is, on whichever
    // monitor that is.
    const QRect painted = remoteCursorRect().toAlignedRect();
    m_remoteCursorPosition.reset();
    updateMonitorViewCursors();
    if (localCursorState() != CursorOn) {
        updateRemoteCursor();
        update(painted);
    }
}

bool RdpView::event(QEvent *event)
{
    switch (event->type()) {
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TouchEnd:
    case QEvent::TouchCancel:
        if (handleTouchEvent(static_cast<QTouchEvent *>(event))) {
            return true;
        }
        break;
    default:
        break;
    }
    return RemoteView::event(event);
}

bool RdpView::handleTouchEvent(QTouchEvent *event)
{
    if (m_rdpConnection->viewOnly() || !m_rdpConnection->hasTouchChannel()) {
        return false;
    }

    if (event->type() == QEvent::TouchBegin && !hasFocus()) {
        setFocus(Qt::MouseFocusReason);
    }

    localPointerUsed();

    const QRect remote = remoteRect();
    const QSize viewSize = size();
    if (remote.isEmpty() || viewSize.isEmpty()) {
        return false;
    }

    const bool canceled = event->type() == QEvent::TouchCancel;
    for (const QEventPoint &point : event->points()) {
        RdpSession::TouchAction action;
        if (canceled) {
            action = RdpSession::TouchAction::End;
        } else {
            switch (point.state()) {
            case QEventPoint::Pressed:
                action = RdpSession::TouchAction::Begin;
                break;
            case QEventPoint::Updated:
                action = RdpSession::TouchAction::Update;
                break;
            case QEventPoint::Released:
                action = RdpSession::TouchAction::End;
                break;
            case QEventPoint::Stationary:
            default:
                continue;
            }
        }

        const QPoint pos = remotePosition(point.position(), remote, viewSize).toPoint();
        m_rdpConnection->sendTouchEvent(point.id(), action, pos);
    }

    event->accept();
    return true;
}

void RdpView::handleMouseEvent(QMouseEvent *event)
{
    if (m_rdpConnection->hasTouchChannel() && event->source() != Qt::MouseEventNotSynthesized) {
        return;
    }
    localPointerUsed();
    m_rdpConnection->sendPointerEvent(event, remotePosition(event->position(), remoteRect(), size()));
}

void RdpView::handleWheelEvent(QWheelEvent *event)
{
    localPointerUsed();
    m_rdpConnection->sendPointerEvent(event, remotePosition(event->position(), remoteRect(), size()));
}

void RdpView::handleFramebufferUpdated(const QRegion &region)
{
    update(updatedViewRect(region.boundingRect(), remoteRect(), size()));
}

void RdpView::focusInEvent(QFocusEvent *event)
{
    m_rdpConnection->syncKeyState();
    RemoteView::focusInEvent(event);
}

bool RdpView::eventFilter(QObject *watched, QEvent *event)
{
    auto *window = qobject_cast<QWidget *>(watched);
    const bool isMonitorWindow = window && m_monitorWindows.contains(window);

    bool scheduleGroupRestore = isMonitorWindow && m_monitorWindowsMinimized && event->type() == QEvent::WindowActivate;
    if (isMonitorWindow && m_monitorWindowsMinimized && event->type() == QEvent::WindowStateChange) {
        const auto *stateEvent = static_cast<QWindowStateChangeEvent *>(event);
        scheduleGroupRestore = stateEvent->oldState() & Qt::WindowMinimized;
    }
    if (scheduleGroupRestore) {
        // Event filters run before QWidget has applied the new window state.
        // Inspect it on the next event-loop iteration instead.
        QTimer::singleShot(0, this, &RdpView::restoreMonitorWindowsIfNeeded);
    }

    if (isMonitorWindow && (event->type() == QEvent::WindowActivate || event->type() == QEvent::WindowDeactivate)) {
        // Monitor windows show the same session, so capture the keyboard
        // there too. Deferred because the active window is not updated yet.
        QTimer::singleShot(0, this, &RdpView::updateKeyboardGrab);
    }
    return RemoteView::eventFilter(watched, event);
}

bool RdpView::hasInputFocus() const
{
    if (RemoteView::hasInputFocus()) {
        return true;
    }
    const QWidget *activeWindow = QApplication::activeWindow();
    return activeWindow && m_monitorWindows.contains(activeWindow);
}

void RdpView::restoreMonitorWindowsIfNeeded()
{
    if (!m_monitorWindowsMinimized) {
        return;
    }

    for (const QWidget *window : std::as_const(m_monitorWindows)) {
        if (!(window->windowState() & Qt::WindowMinimized)) {
            setFullscreenMinimized(false);
            return;
        }
    }
}

void RdpView::showMonitorWindowFullScreen(QWidget *window)
{
    if (!window) {
        return;
    }

    if (QScreen *screen = m_monitorScreens.value(window)) {
        window->setScreen(screen);
        window->setGeometry(screen->geometry());
    }
    window->showFullScreen();
}

QRect RdpView::primaryMonitorRect() const
{
    const auto monitors = m_rdpConnection->monitors();
    const auto primary = std::find_if(monitors.cbegin(), monitors.cend(), [](const RdpSession::MonitorGeometry &monitor) {
        return monitor.primary;
    });
    return primary == monitors.cend() ? QRect{} : primary->virtualRect;
}

void RdpView::createMonitorWindows()
{
    destroyMonitorWindows();
    m_monitorWindowsMinimized = false;

    const auto monitors = m_rdpConnection->monitors();
    if (monitors.isEmpty()) {
        return;
    }

    const auto screens = QGuiApplication::screens();

    for (const auto &monitor : monitors) {
        // The primary monitor is rendered by the RdpView embedded in the
        // full-screen KRDC main window.
        if (monitor.primary) {
            continue;
        }

        if (monitor.id < 0 || monitor.id >= screens.size()) {
            continue;
        }

        QScreen *screen = screens.at(monitor.id);
        if (!screen) {
            continue;
        }

        QWidget *window = new QWidget(nullptr, Qt::Window);
        window->setAttribute(Qt::WA_DeleteOnClose);
        window->setWindowTitle(i18nc("@title:window", "KRDC – Screen %1", monitor.id + 1));
        window->installEventFilter(this);

        auto *layout = new QVBoxLayout(window);
        layout->setContentsMargins(0, 0, 0, 0);

        auto *view = new RdpMonitorView(m_rdpConnection, monitor.virtualRect, window);
        view->installEventFilter(this);
        connect(view, &RdpMonitorView::keyEventReceived, this, [this](QKeyEvent *event) {
            RemoteView::event(event);
        });
        connect(view, &RdpMonitorView::inputMethodEventReceived, this, &RdpView::inputMethodEvent);
        connect(view, &RdpMonitorView::focusLost, m_rdpConnection, &RemoteConnection::releaseKeys);
        view->setRemoteCursor(m_remoteCursor);
        connect(view, &RdpMonitorView::pointerUsed, this, &RdpView::localPointerUsed);
        view->showLocalCursor(localCursorState() == CursorOn);
        view->setRemoteCursorPosition(m_remoteCursorPosition);
        layout->addWidget(view);

        window->setScreen(screen);
        window->setGeometry(screen->geometry());
        m_monitorWindows.push_back(window);
        m_monitorScreens.insert(window, screen);
        showMonitorWindowFullScreen(window);
    }
}

void RdpView::updateMonitorViewCursors()
{
    // The cursor is on one monitor, and is painted or not on all of them alike
    for (QWidget *window : std::as_const(m_monitorWindows)) {
        if (auto *monitorView = window->findChild<RdpMonitorView *>()) {
            monitorView->setRemoteCursorPosition(m_remoteCursorPosition);
        }
    }
}

void RdpView::destroyMonitorWindows()
{
    m_monitorWindowsMinimized = false;
    for (QWidget *window : std::as_const(m_monitorWindows)) {
        if (!window) {
            continue;
        }
        window->close();
        window->deleteLater();
    }
    m_monitorWindows.clear();
    m_monitorScreens.clear();
}
