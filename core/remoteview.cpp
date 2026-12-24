/*
    SPDX-FileCopyrightText: 2002-2003 Tim Jansen <tim@tjansen.de>
    SPDX-FileCopyrightText: 2007-2008 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2021 Rafał Lalik <rafallalik@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "remoteview.h"
#include "settings.h"

#include <KLazyLocalizedString>
#include <KLocalizedString>
#include <KPasswordDialog>

#include <QAbstractScrollArea>
#include <QAction>
#include <QEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <utility>

#ifdef HAVE_WAYLAND
#include "waylandinhibition_p.h"
#endif

struct HostKey {
    // X11 keysym from nativeVirtualKey(). Qt::Key can't tell left from right.
    quint32 keysym;
    KLazyLocalizedString name;
};

// nullptr if the host key is disabled
static const HostKey *configuredHostKey()
{
    static constexpr HostKey rightCtrl{0xffe4, kli18n("Right Ctrl")};
    static constexpr HostKey rightAlt{0xffea, kli18n("Right Alt")};
    static constexpr HostKey rightMeta{0xffec, kli18n("Right Meta")};

    switch (Settings::hostKey()) {
    case Settings::EnumHostKey::RightCtrl:
        return &rightCtrl;
    case Settings::EnumHostKey::RightAlt:
        return &rightAlt;
    case Settings::EnumHostKey::RightMeta:
        return &rightMeta;
    default:
        return nullptr;
    }
}

bool RemoteView::isHostKey(const QKeyEvent *event)
{
    const HostKey *hostKey = configuredHostKey();
    return hostKey && event->nativeVirtualKey() == hostKey->keysym;
}

RemoteView::RemoteView(RemoteConnection *connection, QWidget *parent)
    : QWidget(parent)
    , m_connection(connection)
{
    resize(0, 0);
    installEventFilter(this);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);

    connection->setLocalDisplay([this] {
        return RemoteConnection::LocalDisplay{screen(), availableSize(), devicePixelRatioF()};
    });
    connect(connection, &RemoteConnection::statusChanged, this, &RemoteView::handleStatusChanged);
    connect(connection, &RemoteConnection::viewOnlyChanged, this, &RemoteView::handleViewOnlyChanged);
    connect(connection, &RemoteConnection::framebufferResized, this, &RemoteView::handleFramebufferResized);
    connect(connection, &RemoteConnection::framebufferUpdated, this, &RemoteView::handleFramebufferUpdated);
    connect(connection, &RemoteConnection::cursorChanged, this, &RemoteView::setRemoteCursor);
    connect(connection, &RemoteConnection::loginRequested, this, &RemoteView::askForLogin);
#ifdef USE_SSH_TUNNEL
    connect(connection, &RemoteConnection::sshHostKeyConfirmationRequested, this, &RemoteView::confirmSshHostKey);
#endif
    connect(connection, &RemoteConnection::quitting, this, [this] {
        if (m_prompt) {
            m_prompt->disconnect(this);
            m_prompt->close();
        }
    });

#ifdef HAVE_WAYLAND
    if (qGuiApp->platformName() == QLatin1String("wayland")) {
        m_inhibition.reset(new WaylandInhibition(this));
    }
#endif
}

RemoteView::~RemoteView()
{
    // The connection can emit signals while it is deleted
    m_connection->disconnect(this);
    delete m_connection;

#ifdef HAVE_WAYLAND
    if (qGuiApp->platformName() == QLatin1String("wayland")) {
        if (m_inhibition && m_inhibition->shortcutsAreInhibited()) {
            m_inhibition->disableInhibition();
        }
    }
#endif
}

RemoteConnection *RemoteView::connection() const
{
    return m_connection;
}

void RemoteView::handleStatusChanged(RemoteConnection::RemoteStatus status)
{
    if (status != RemoteConnection::Connected) {
        m_pendingHostKey.reset();
    }
    updateKeyboardGrab();
}

qreal RemoteView::zoomFactor() const
{
    return m_zoom;
}

qreal RemoteView::currentZoom() const
{
    return m_horizontalFactor * devicePixelRatioF();
}

void RemoteView::updateConfiguration()
{
    m_connection->updateConfiguration();
    updateKeyboardGrab();
}

void RemoteView::handleViewOnlyChanged(bool viewOnly)
{
    if (viewOnly) {
        setCursor(localDefaultCursor());
        m_pendingHostKey.reset();
    } else {
        showLocalCursor(m_localCursorState);
    }
    updateKeyboardGrab();
}

bool RemoteView::keyboardCaptured() const
{
    return m_connection->acceptsInput() && hasInputFocus();
}

void RemoteView::updateKeyboardGrab()
{
    const bool captured = keyboardCaptured();
    setKeyboardGrabbed(captured);
    if (m_keyboardCaptured != captured) {
        m_keyboardCaptured = captured;
        Q_EMIT keyboardCapturedChanged(captured);
    }
}

bool RemoteView::hasInputFocus() const
{
    return m_hasFocus;
}

QString RemoteView::hostKeyName()
{
    const HostKey *hostKey = configuredHostKey();
    return hostKey ? hostKey->name.toString() : QString();
}

void RemoteView::setFocusControlsAction(QAction *action)
{
    m_focusControlsAction = action;
}

QPixmap RemoteView::takeScreenshot()
{
    return grab();
}

void RemoteView::showLocalCursor(LocalCursorState state)
{
    m_localCursorState = state;
}

RemoteView::LocalCursorState RemoteView::localCursorState() const
{
    return m_localCursorState;
}

bool RemoteView::scaling() const
{
    return m_scale;
}

QSize RemoteView::availableSize() const
{
    return parentWidget() ? parentWidget()->size() : QSize();
}

QSize RemoteView::sizeWithoutScrollBars() const
{
    const auto *scrollArea = parentWidget() ? qobject_cast<const QAbstractScrollArea *>(parentWidget()->parentWidget()) : nullptr;
    return scrollArea ? scrollArea->maximumViewportSize() : RemoteView::availableSize();
}

bool RemoteView::windowFollowsFramebuffer() const
{
    return true;
}

void RemoteView::enableScaling(bool scale)
{
    m_scale = scale && m_connection->supportsScaling();

    if (m_scale) {
        setMaximumSize(QSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX));
        setMinimumSize(1, 1);
        if (parentWidget()) {
            scaleResize(parentWidget()->width(), parentWidget()->height());
        }
    } else {
        applyZoom();
    }
}

void RemoteView::applyZoom()
{
    m_horizontalFactor = m_verticalFactor = m_zoom / devicePixelRatioF();

    const QSize framebufferSize = m_connection->framebufferSize();
    if (framebufferSize.isEmpty()) {
        return;
    }

    const QSize size = (QSizeF(framebufferSize) * m_horizontalFactor).toSize();
    setMaximumSize(size); // This is a hack to force Qt to center the view in the scroll area
    setMinimumSize(size);
    resize(size);
}

void RemoteView::setZoomFactor(qreal factor)
{
    m_zoom = factor;
    if (!scaling()) {
        enableScaling(false); // applies the zoom
    }
}

void RemoteView::switchFullscreen(bool /*on*/)
{
    // The view may move to another window, so grab again
    setKeyboardGrabbed(false);
    updateKeyboardGrab();
}

void RemoteView::setFullscreenMinimized(bool /*minimized*/)
{
}

void RemoteView::scaleResize(int w, int h)
{
    const QSize framebufferSize = m_connection->framebufferSize();
    if (!m_scale || w <= 0 || h <= 0 || framebufferSize.isEmpty()) {
        return;
    }

    m_horizontalFactor = static_cast<qreal>(w) / framebufferSize.width();
    m_verticalFactor = static_cast<qreal>(h) / framebufferSize.height();
    if (Settings::keepAspectRatio()) {
        m_verticalFactor = m_horizontalFactor = qMin(m_verticalFactor, m_horizontalFactor);
    }

    const QSize size(framebufferSize.width() * m_horizontalFactor, framebufferSize.height() * m_verticalFactor);
    setMaximumSize(size); // This is a hack to force Qt to center the view in the scroll area
    resize(size);
}

void RemoteView::handleFramebufferResized()
{
    if (m_connection->framebufferSize().isEmpty()) {
        return;
    }

    if (m_scale) {
        setMaximumSize(QSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX));
        if (parentWidget()) {
            scaleResize(parentWidget()->width(), parentWidget()->height());
        }
    } else {
        applyZoom();
        if (windowFollowsFramebuffer()) {
            Q_EMIT framebufferSizeChanged(width(), height());
        }
    }
    update();
}

void RemoteView::handleDevicePixelRatioChange()
{
    handleFramebufferResized();
}

void RemoteView::handleFramebufferUpdated(const QRegion &region)
{
    QRegion viewRegion;
    for (const QRect &rect : region) {
        viewRegion += QRectF(rect.x() * m_horizontalFactor, rect.y() * m_verticalFactor, rect.width() * m_horizontalFactor, rect.height() * m_verticalFactor)
                          .toAlignedRect()
                          .adjusted(-1, -1, 1, 1);
    }
    update(viewRegion);
}

void RemoteView::paintEvent(QPaintEvent *event)
{
    if (m_horizontalFactor <= 0.0 || m_verticalFactor <= 0.0) {
        return;
    }

    m_connection->withFramebuffer([this, event](const QImage &framebuffer) {
        QPainter painter(this);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        for (const QRect &rect : event->region()) {
            const QRectF source(rect.x() / m_horizontalFactor,
                                rect.y() / m_verticalFactor,
                                rect.width() / m_horizontalFactor,
                                rect.height() / m_verticalFactor);
            painter.drawImage(QRectF(rect), framebuffer, source);
        }
    });
}

QPointF RemoteView::framebufferPosition(const QPointF &position) const
{
    // The epsilon stops exact pixel positions rounding down
    return {std::floor(position.x() / m_horizontalFactor + 1e-6), std::floor(position.y() / m_verticalFactor + 1e-6)};
}

void RemoteView::handleMouseEvent(QMouseEvent *event)
{
    // QMouseEvent::position() can be rounded (bug in Qt), but QMouseEvent::globalPosition() is not.
    const QPointF globalPosition = event->globalPosition();
    const QPointF position = event->position().toPoint() + (globalPosition - globalPosition.toPoint());
    m_connection->sendPointerEvent(event, framebufferPosition(position));
}

void RemoteView::handleWheelEvent(QWheelEvent *event)
{
    m_connection->sendPointerEvent(event, framebufferPosition(event->position()));
}

void RemoteView::setRemoteCursor(const QCursor &cursor)
{
    setCursor(m_localCursorState == CursorOn ? localDefaultCursor() : cursor);
}

void RemoteView::openPrompt(QDialog *dialog, const std::function<void(int result)> &onFinished)
{
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    m_prompt = dialog;
    connect(dialog, &QDialog::finished, this, onFinished);
    dialog->open();
}

void RemoteView::askForLogin(const RemoteConnection::LoginRequest &request)
{
    KPasswordDialog::KPasswordDialogFlags flags;
    flags.setFlag(KPasswordDialog::ShowUsernameLine, request.needsUser);
    flags.setFlag(KPasswordDialog::ShowDomainLine, request.needsDomain);
    flags.setFlag(KPasswordDialog::ShowKeepPassword, request.canSavePassword);

    auto *dialog = new KPasswordDialog(this, flags);
    dialog->setPrompt(request.prompt);
    dialog->setKeepPassword(request.savePassword);
    if (request.needsUser) {
        dialog->setUsername(request.login.user);
    }
    if (request.needsDomain) {
        dialog->setDomain(request.login.domain);
    }
    dialog->setPassword(request.login.password);
    if (!request.error.isEmpty()) {
        dialog->showErrorMessage(request.error, KPasswordDialog::PasswordError);
    }

    openPrompt(dialog, [this, dialog](int result) {
        if (result == QDialog::Accepted) {
            m_connection->provideLogin({dialog->username(), dialog->domain(), dialog->password()}, dialog->keepPassword());
        } else {
            m_connection->refuseLogin();
        }
    });
}

#ifdef USE_SSH_TUNNEL
void RemoteView::confirmSshHostKey(const QString &host, int port, const QString &fingerprint)
{
    auto *dialog = new QMessageBox(QMessageBox::Warning, i18nc("@title:window", "Verify SSH Host Key"), {}, QMessageBox::Cancel, this);
    dialog->setOption(QMessageBox::Option::DontUseNativeDialog);
    dialog->setTextFormat(Qt::PlainText);
    dialog->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    dialog->setText(i18nc("@info", "The SSH server %1 on port %2 presented an unknown host key.\n\nFingerprint: %3", host, QString::number(port), fingerprint));
    dialog->setInformativeText(i18nc("@info",
                                     "Compare the fingerprint with one obtained from your server administrator through a trusted channel. "
                                     "If it matches, save the key and continue connecting."));
    const QAbstractButton *trustButton = dialog->addButton(i18nc("@action:button", "Trust and Connect"), QMessageBox::AcceptRole);
    dialog->setDefaultButton(QMessageBox::Cancel);
    dialog->setEscapeButton(QMessageBox::Cancel);

    openPrompt(dialog, [this, dialog, trustButton](int) {
        if (dialog->clickedButton() == trustButton) {
            m_connection->acceptSshHostKey();
        } else {
            m_connection->cancel();
        }
    });
}
#endif

QCursor RemoteView::localDefaultCursor() const
{
    return QCursor(Qt::ArrowCursor);
}

void RemoteView::focusInEvent(QFocusEvent *event)
{
    m_hasFocus = true;
    updateKeyboardGrab();

    QWidget::focusInEvent(event);
}

void RemoteView::focusOutEvent(QFocusEvent *event)
{
    // hasFocus() stays true while a popup is open, so track it ourselves
    m_hasFocus = false;
    updateKeyboardGrab();

    // A held-back host key was never sent, just drop it
    m_pendingHostKey.reset();
    m_connection->releaseKeys();

    QWidget::focusOutEvent(event);
}

bool RemoteView::event(QEvent *event)
{
    switch (event->type()) {
    case QEvent::KeyPress:
    case QEvent::KeyRelease: {
        auto keyEvent = static_cast<QKeyEvent *>(event);
        if (keyboardCaptured() && isHostKey(keyEvent)) {
            if (m_pendingHostKey && keyEvent->isAutoRepeat()) {
                return true;
            }
            if (event->type() == QEvent::KeyPress && !keyEvent->isAutoRepeat() && !m_connection->hasPressedModifiers()) {
                // Could be a tap or a modifier, hold it back until we know.
                // With another modifier down it is already a combination.
                m_pendingHostKey.reset(keyEvent->clone());
                return true;
            }
            if (m_pendingHostKey) {
                // Tapped
                m_pendingHostKey.reset();
                Q_EMIT keyboardReleaseRequested();
                return true;
            }
        } else {
            flushPendingHostKey();
        }

        m_connection->sendKeyEvent(keyEvent);
        return true;
        break;
    }
    case QEvent::MouseButtonDblClick:
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::MouseMove:
        handleMouseEvent(static_cast<QMouseEvent *>(event));
        return true;
        break;
    case QEvent::Wheel:
        handleWheelEvent(static_cast<QWheelEvent *>(event));
        return true;
        break;
    case QEvent::DevicePixelRatioChange:
        handleDevicePixelRatioChange();
        return QWidget::event(event);
        break;
    default:
        return QWidget::event(event);
    }
}

bool RemoteView::eventFilter(QObject *obj, QEvent *event)
{
    if (obj == this && event->type() == QEvent::KeyPress && !keyboardCaptured()) {
        const auto *keyEvent = static_cast<QKeyEvent *>(event);
        const int key = keyEvent->key();
        const auto modifiers = keyEvent->modifiers();
        const bool tabKey = key == Qt::Key_Tab || key == Qt::Key_Backtab;
        if (tabKey && (modifiers & ~Qt::ShiftModifier) == Qt::NoModifier) {
            focusNextPrevChild(key == Qt::Key_Tab && !modifiers.testFlag(Qt::ShiftModifier));
            return true;
        }
    }
    if (m_connection->viewOnly()) {
        if (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease || event->type() == QEvent::MouseButtonDblClick
            || event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease || event->type() == QEvent::Wheel
            || event->type() == QEvent::MouseMove) {
            return true;
        }
    } else if (event->type() == QEvent::ShortcutOverride && keyboardCaptured()) {
        if (!configuredHostKey() && m_focusControlsAction && m_focusControlsAction->isEnabled()) {
            const auto key = static_cast<const QKeyEvent *>(event)->keyCombination();
            // Let Qt handle the full sequence after matching the first chord here.
            if (std::ranges::any_of(m_focusControlsAction->shortcuts(), [key](const QKeySequence &shortcut) {
                    return !shortcut.isEmpty() && shortcut[0] == key;
                })) {
                return false;
            }
        }
        // Keep the key from triggering a local shortcut
        event->accept();
        return true;
    } else if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick || event->type() == QEvent::Wheel) {
        // Host key + click: send it as a modifier
        flushPendingHostKey();
    }

    return QWidget::eventFilter(obj, event);
}

void RemoteView::sendTypedKey(QKeyEvent *event)
{
    if (keyboardCaptured()) {
        m_connection->sendTypedKey(event);
    }
}

void RemoteView::flushPendingHostKey()
{
    if (m_pendingHostKey) {
        const std::unique_ptr<QKeyEvent> hostKey = std::move(m_pendingHostKey);
        m_connection->sendKeyEvent(hostKey.get());
    }
}

void RemoteView::setKeyboardGrabbed(bool grab)
{
    if (m_keyboardIsGrabbed == grab) {
        return;
    }
    m_keyboardIsGrabbed = grab;

    if (grab) {
        grabKeyboard();
#ifdef HAVE_WAYLAND
        if (qGuiApp->platformName() == QLatin1String("wayland")) {
            m_inhibition->enableInhibition();
        }
#endif
    } else {
#ifdef HAVE_WAYLAND
        if (qGuiApp->platformName() == QLatin1String("wayland")) {
            m_inhibition->disableInhibition();
        }
#endif
        releaseKeyboard();
    }
}
