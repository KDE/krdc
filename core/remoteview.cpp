/*
    SPDX-FileCopyrightText: 2002-2003 Tim Jansen <tim@tjansen.de>
    SPDX-FileCopyrightText: 2007-2008 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2021 Rafał Lalik <rafallalik@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "remoteview.h"
#include "krdc_debug.h"
#include "settings.h"

#include <KPasswordDialog>

#include <KModifierKeyInfo>
#include <QAction>
#include <QApplication>
#include <QBitmap>
#include <QCryptographicHash>
#include <QEvent>
#include <QImage>
#include <QKeyEvent>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QWheelEvent>

#include <qt6keychain/keychain.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <utility>

#ifdef HAVE_WAYLAND
#include "waylandinhibition_p.h"
#endif

#include <KLazyLocalizedString>
#include <KLocalizedString>

#include "hostpreferences.h"

struct HostKey {
    // X11 keysym from nativeVirtualKey(). Qt::Key can't tell left from right.
    quint32 keysym;
    KLazyLocalizedString name;
};

// nullptr if the host key is disabled
static const HostKey *configuredHostKey()
{
    static const HostKey rightCtrl{0xffe4, kli18n("Right Ctrl")};
    static const HostKey rightAlt{0xffea, kli18n("Right Alt")};
    static const HostKey rightMeta{0xffec, kli18n("Right Meta")};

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

static bool isModifierKey(int key)
{
    switch (key) {
    case Qt::Key_Shift:
    case Qt::Key_Control:
    case Qt::Key_Meta:
    case Qt::Key_Alt:
    case Qt::Key_AltGr:
    case Qt::Key_Super_L:
    case Qt::Key_Super_R:
    case Qt::Key_Hyper_L:
    case Qt::Key_Hyper_R:
        return true;
    default:
        return false;
    }
}

const RemoteView::NativeKey *RemoteView::nativeKey(Qt::Key key)
{
    static const NativeKey keys[] = {
        {Qt::Key_Control, 37, 0xffe3, Qt::ControlModifier}, // Control_L
        {Qt::Key_Alt, 64, 0xffe9, Qt::AltModifier}, // Alt_L
        {Qt::Key_Shift, 50, 0xffe1, Qt::ShiftModifier}, // Shift_L
        {Qt::Key_Meta, 133, 0xffeb, Qt::MetaModifier}, // Super_L
        {Qt::Key_Delete, 119, 0xffff, Qt::NoModifier},
        {Qt::Key_Print, 107, 0xff61, Qt::NoModifier},
        {Qt::Key_F1, 67, 0xffbe, Qt::NoModifier},
        {Qt::Key_F2, 68, 0xffbf, Qt::NoModifier},
        {Qt::Key_F3, 69, 0xffc0, Qt::NoModifier},
        {Qt::Key_F4, 70, 0xffc1, Qt::NoModifier},
        {Qt::Key_F5, 71, 0xffc2, Qt::NoModifier},
        {Qt::Key_F6, 72, 0xffc3, Qt::NoModifier},
        {Qt::Key_F7, 73, 0xffc4, Qt::NoModifier},
        {Qt::Key_F8, 74, 0xffc5, Qt::NoModifier},
        {Qt::Key_F9, 75, 0xffc6, Qt::NoModifier},
        {Qt::Key_F10, 76, 0xffc7, Qt::NoModifier},
        {Qt::Key_F11, 95, 0xffc8, Qt::NoModifier},
        {Qt::Key_F12, 96, 0xffc9, Qt::NoModifier},
    };
    for (const NativeKey &entry : keys) {
        if (entry.key == key) {
            return &entry;
        }
    }
    return nullptr;
}

bool RemoteView::usKeyboardKey(char32_t character, NativeKey *key, bool *shift)
{
    // Characters of each key row, without and with Shift, and the evdev code of its first key
    static const struct {
        const char *unshifted;
        const char *shifted;
        quint32 firstCode;
    } rows[] = {
        {"1234567890-=", "!@#$%^&*()_+", 2},
        {"qwertyuiop[]", "QWERTYUIOP{}", 16},
        {"asdfghjkl;'`", "ASDFGHJKL:\"~", 30},
        {"\\", "|", 43},
        {"zxcvbnm,./", "ZXCVBNM<>?", 44},
    };
    constexpr quint32 xkbOffset = 8;

    *shift = false;
    switch (character) {
    case U'\n':
        *key = {Qt::Key_Return, 28 + xkbOffset, 0xff0d, Qt::NoModifier};
        return true;
    case U'\t':
        *key = {Qt::Key_Tab, 15 + xkbOffset, 0xff09, Qt::NoModifier};
        return true;
    case U' ':
        *key = {Qt::Key_Space, 57 + xkbOffset, 0x20, Qt::NoModifier};
        return true;
    default:
        break;
    }
    if (character == 0 || character > 0x7f) {
        return false;
    }

    const char c = static_cast<char>(character);
    for (const auto &row : rows) {
        for (const bool shifted : {false, true}) {
            const char *characters = shifted ? row.shifted : row.unshifted;
            if (const char *found = strchr(characters, c)) {
                // Qt names letter keys by their capital; ASCII keysyms match the character
                const auto qtKey = static_cast<Qt::Key>(QChar::toUpper(character));
                *key = {qtKey, row.firstCode + quint32(found - characters) + xkbOffset, character, Qt::NoModifier};
                *shift = shifted;
                return true;
            }
        }
    }
    return false;
}

void RemoteView::sendKeys(const QList<NativeKey> &keys)
{
    if (m_status != Connected || m_viewOnly) {
        return;
    }

    Qt::KeyboardModifiers modifiers;
    for (const NativeKey &key : keys) {
        modifiers |= key.modifier;
        QKeyEvent event(QEvent::KeyPress, key.key, modifiers, key.scanCode, key.keysym, 0);
        handleKeyEvent(&event);
    }
    for (auto it = keys.crbegin(); it != keys.crend(); ++it) {
        QKeyEvent event(QEvent::KeyRelease, it->key, modifiers, it->scanCode, it->keysym, 0);
        handleKeyEvent(&event);
        modifiers &= ~it->modifier;
    }
}

// Tags clipboard data krdc sets with the RemoteView that received it
static constexpr const char s_clipboardSourceMime[] = "application/x-krdc-source-view";

static const QString KEYCHAIN_SERVICE_NAME = QLatin1String("KRDC");

// Digest of the shareable content of clipboard data, ignoring krdc's tags
static QByteArray clipboardFingerprint(const QMimeData *data)
{
    QCryptographicHash hash(QCryptographicHash::Sha1);
    if (data->hasText()) {
        // Line endings differ between platforms; do not let them look like new content
        hash.addData(data->text().remove(QLatin1Char('\r')).toUtf8());
    }
    hash.addData(QByteArrayView("\0html\0", 7));
    if (data->hasHtml()) {
        hash.addData(data->html().toUtf8());
    }
    hash.addData(QByteArrayView("\0image\0", 8));
    if (data->hasImage()) {
        const QImage image = qvariant_cast<QImage>(data->imageData());
        hash.addData(QByteArrayView(reinterpret_cast<const char *>(image.constBits()), image.sizeInBytes()));
    }
    return hash.result();
}

RemoteView::RemoteView(QWidget *parent)
    : QWidget(parent)
    , m_status(Disconnected)
    , m_host(QString())
    , m_port(0)
    , m_viewOnly(false)
    , m_scale(false)
    , m_zoom(1.0)
    , m_clipboard(nullptr)
    , m_localCursorState(CursorOff)
#ifdef USE_SSH_TUNNEL
    , m_sshTunnelThread(nullptr)
#endif
{
    resize(0, 0);
    installEventFilter(this);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);

    // Servers and remote applications drop keys that arrive in a burst
    m_typingTimer.setSingleShot(true);
    m_typingTimer.setInterval(typingInterval);
    connect(&m_typingTimer, &QTimer::timeout, this, &RemoteView::typeNextCharacter);

    static std::atomic<quint64> clipboardSourceCounter{0};
    m_clipboardSourceId = ++clipboardSourceCounter;

    m_clipboard = QApplication::clipboard();
    connect(m_clipboard, &QClipboard::dataChanged, this, &RemoteView::localClipboardChanged);

    m_modifierKeyInfo = new KModifierKeyInfo(this);

#ifdef HAVE_WAYLAND
    if (qGuiApp->platformName() == QLatin1String("wayland")) {
        m_inhibition.reset(new WaylandInhibition(this));
    }
#endif
}

RemoteView::~RemoteView()
{
#ifdef HAVE_WAYLAND
    if (qGuiApp->platformName() == QLatin1String("wayland")) {
        if (m_inhibition && m_inhibition->shortcutsAreInhibited()) {
            m_inhibition->disableInhibition();
        }
    }
#endif
}

RemoteView::RemoteStatus RemoteView::status() const
{
    return m_status;
}

void RemoteView::reportError(const ConnectionError &error)
{
    qCWarning(KRDC) << "Connection error at stage" << ConnectionError::stageName(error.stage) << ":" << error.message << error.details;
    Q_EMIT connectionError(error);
}

void RemoteView::setCanceledByUser()
{
    m_canceledByUser = true;
}

bool RemoteView::canceledByUser() const
{
    return m_canceledByUser;
}

ConnectionError::Stage RemoteView::stageForCurrentStatus() const
{
    switch (m_status) {
    case Connected:
        return ConnectionError::Stage::ConnectionLost;
    case Authenticating:
        return ConnectionError::Stage::Authentication;
    case Preparing:
        return ConnectionError::Stage::Session;
    case Connecting:
        return ConnectionError::Stage::Network;
    default:
        return ConnectionError::Stage::Unknown;
    }
}

void RemoteView::setStatus(RemoteView::RemoteStatus s)
{
    if (m_status == s) {
        return;
    }

    if (((1 + m_status) != s) && (s != Disconnected)) {
        // follow state transition rules

        if (s == Disconnecting) {
            if (m_status == Disconnected) {
                return;
            }
        } else {
            Q_ASSERT(((int)s) >= 0);
            if (m_status > s) {
                m_status = Disconnected;
                Q_EMIT statusChanged(Disconnected);
            }
            // smooth state transition
            RemoteStatus origState = m_status;
            for (int i = origState; i < s; ++i) {
                m_status = (RemoteStatus)i;
                Q_EMIT statusChanged((RemoteStatus)i);
            }
        }
    }
    m_status = s;
    if (m_status != Connected) {
        m_pendingHostKey.reset();
    }
    updateKeyboardGrab();
    Q_EMIT statusChanged(m_status);
}

bool RemoteView::supportsScaling() const
{
    return false;
}

bool RemoteView::supportsLocalCursor() const
{
    return false;
}

bool RemoteView::supportsViewOnly() const
{
    return false;
}

bool RemoteView::supportsClipboardSharing() const
{
    return false;
}

qreal RemoteView::zoomFactor() const
{
    return m_zoom;
}

qreal RemoteView::currentZoom() const
{
    return scaling() ? 1.0 : m_zoom;
}

void RemoteView::sendKeyCombination(QKeyCombination combination)
{
    QList<NativeKey> keys;
    for (const Qt::Key modifier : {Qt::Key_Control, Qt::Key_Alt, Qt::Key_Shift, Qt::Key_Meta}) {
        const NativeKey *native = nativeKey(modifier);
        if (combination.keyboardModifiers() & native->modifier) {
            keys << *native;
        }
    }
    const NativeKey *key = nativeKey(combination.key());
    if (!key) {
        qCWarning(KRDC) << "Cannot send key" << combination.key();
        return;
    }
    keys << *key;
    sendKeys(keys);
}

void RemoteView::typeText(const QString &text)
{
    const bool wasTyping = isTyping();
    m_typingQueue.append(text.toUcs4());
    if (!wasTyping && isTyping()) {
        Q_EMIT typingStarted();
        typeNextCharacter();
    }
}

bool RemoteView::isTyping() const
{
    return !m_typingQueue.isEmpty();
}

void RemoteView::stopTyping()
{
    if (!isTyping()) {
        return;
    }
    m_typingQueue.clear();
    m_typingTimer.stop();
    Q_EMIT typingFinished(std::exchange(m_typingSkipped, 0));
}

void RemoteView::typeNextCharacter()
{
    if (m_status != Connected || m_viewOnly) {
        stopTyping();
        return;
    }

    if (!typeCharacter(m_typingQueue.takeFirst())) {
        ++m_typingSkipped;
    }
    if (m_typingQueue.isEmpty()) {
        Q_EMIT typingFinished(std::exchange(m_typingSkipped, 0));
    } else {
        m_typingTimer.start();
    }
}

bool RemoteView::typeCharacter(char32_t character)
{
    NativeKey key;
    bool shift;
    if (!usKeyboardKey(character, &key, &shift)) {
        return false;
    }
    sendKeys(shift ? QList<NativeKey>{*nativeKey(Qt::Key_Shift), key} : QList<NativeKey>{key});
    return true;
}

QString RemoteView::host() const
{
    return m_host;
}

QSize RemoteView::framebufferSize()
{
    return QSize(0, 0);
}

void RemoteView::startQuitting()
{
    startQuittingConnection();

#ifdef USE_SSH_TUNNEL
    if (m_sshTunnelThread) {
        delete m_sshTunnelThread;
        m_sshTunnelThread = nullptr;
    }
#endif
}

bool RemoteView::isQuitting() const
{
    return false;
}

int RemoteView::port() const
{
    return m_port;
}

bool RemoteView::start()
{
#ifdef USE_SSH_TUNNEL
    HostPreferences *prefs = hostPreferences();
    if (prefs->useSshTunnel()) {
        Q_ASSERT(!m_sshTunnelThread);

        m_sshTunnelThread = new SshTunnelThread(m_host.toUtf8(),
                                                m_port,
                                                /* tunnelPort */ 0,
                                                prefs->sshTunnelPort(),
                                                prefs->sshTunnelUserName().toUtf8(),
                                                prefs->useSshTunnelLoopback());
        connect(m_sshTunnelThread, &SshTunnelThread::hostKeyConfirmationRequested, this, &RemoteView::sshConfirmHostKey, Qt::QueuedConnection);
        connect(m_sshTunnelThread, &SshTunnelThread::passwordRequest, this, &RemoteView::sshRequestPassword, Qt::QueuedConnection);
        connect(m_sshTunnelThread, &SshTunnelThread::errorMessage, this, &RemoteView::sshErrorMessage);

        m_host = QStringLiteral("127.0.0.1");

        connect(m_sshTunnelThread, &SshTunnelThread::listenReady, this, [this] {
            if (!m_sshTunnelThread) {
                return; // quit after the tunnel's thread queued this
            }
            if (m_saveSshPassword) {
                m_saveSshPassword = false;
                saveWalletSshPassword();
            }
            m_port = m_sshTunnelThread->tunnelPort();
            startConnection();
        });
        m_sshTunnelThread->start();
        return true;
    }
#endif
    return startConnection();
}

void RemoteView::updateConfiguration()
{
    updateKeyboardGrab();
}

void RemoteView::keyEvent(QKeyEvent *)
{
}

bool RemoteView::viewOnly() const
{
    return m_viewOnly;
}

void RemoteView::setViewOnly(bool viewOnly)
{
    m_viewOnly = viewOnly;

    if (viewOnly) {
        setCursor(localDefaultCursor());
        m_pendingHostKey.reset();
        unpressKeys();
        unpressModifiers();
    } else {
        showLocalCursor(m_localCursorState);
    }
    updateKeyboardGrab();
}

bool RemoteView::keyboardCaptured() const
{
    return m_status == Connected && !m_viewOnly && hasInputFocus();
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

void RemoteView::enableScaling(bool scale)
{
    m_scale = scale;
}

void RemoteView::setZoomFactor(qreal factor)
{
    m_zoom = factor;
    if (!scaling()) {
        enableScaling(false); // applies the zoom
    }
}

void RemoteView::switchFullscreen(bool on)
{
    Q_UNUSED(on);
    // The view may move to another window, so grab again
    setKeyboardGrabbed(false);
    updateKeyboardGrab();
}

void RemoteView::setFullscreenMinimized(bool minimized)
{
    Q_UNUSED(minimized);
}

void RemoteView::scaleResize(int, int)
{
}

QUrl RemoteView::url() const
{
    return m_url;
}

bool RemoteView::passwordStorageEnabled() const
{
    return Settings::walletSupport();
}

void RemoteView::initializePasswordDialog(KPasswordDialog &dialog)
{
    dialog.setKeepPassword(passwordStorageEnabled() && hostPreferences()->walletSupport());
}

bool RemoteView::acceptPasswordDialog(const KPasswordDialog &dialog)
{
    // Disabling storage globally must not overwrite the host's preferred default.
    if (!passwordStorageEnabled()) {
        return false;
    }
    hostPreferences()->setWalletSupport(dialog.keepPassword());
    return dialog.keepPassword();
}

void RemoteView::readWalletPassword(std::function<void(const QString &)> onRead, bool fromUserNameOnly)
{
    readWalletPasswordForKey(fromUserNameOnly ? m_url.userName() : m_url.toDisplayString(QUrl::StripTrailingSlash), std::move(onRead));
}

void RemoteView::saveWalletPassword(const QString &password, bool fromUserNameOnly)
{
    saveWalletPasswordForKey(fromUserNameOnly ? m_url.userName() : m_url.toDisplayString(QUrl::StripTrailingSlash), password);
}

void RemoteView::deleteWalletPassword(bool fromUserNameOnly)
{
    deleteWalletPasswordForKey(fromUserNameOnly ? m_url.userName() : m_url.toDisplayString(QUrl::StripTrailingSlash));
}

void RemoteView::readWalletPasswordForKey(const QString &key, std::function<void(const QString &)> onRead)
{
    if (!passwordStorageEnabled()) {
        onRead(QString());
        return;
    }

    // Not a child of the view: QtKeychain backends may not support deleting a running job.
    auto *job = new QKeychain::ReadPasswordJob(KEYCHAIN_SERVICE_NAME, qApp);
    job->setKey(key);
    connect(job, &QKeychain::Job::finished, this, [this, job, onRead = std::move(onRead)]() {
        if (isQuitting()) {
            return;
        }

        QString password;
        switch (job->error()) {
        case QKeychain::NoError:
            qCDebug(KRDC) << "Password read OK";
            password = job->textData();
            break;
        case QKeychain::EntryNotFound:
            qCDebug(KRDC) << "Password not found";
            break;
        default:
            qCDebug(KRDC) << "QtKeychain read error:" << job->errorString();
            break;
        }
        onRead(password);
    });
    job->start();
}

void RemoteView::saveWalletPasswordForKey(const QString &key, const QString &password, std::function<void()> onSaved)
{
    if (!passwordStorageEnabled() || password.isEmpty()) {
        return;
    }

    // Let an authenticated credential finish saving even if its view is closed.
    // QtKeychain deletes the job after emitting finished().
    auto *job = new QKeychain::WritePasswordJob(KEYCHAIN_SERVICE_NAME, qApp);
    job->setKey(key);
    job->setTextData(password);
    connect(job, &QKeychain::Job::finished, job, [job]() {
        if (job->error() == QKeychain::NoError) {
            qCDebug(KRDC) << "Password write OK";
        } else {
            qCDebug(KRDC) << "QtKeychain write error:" << job->errorString();
        }
    });
    if (onSaved) {
        connect(job, &QKeychain::Job::finished, this, [job, onSaved = std::move(onSaved)]() {
            if (job->error() == QKeychain::NoError) {
                onSaved();
            }
        });
    }
    // Even a backend that finishes immediately must not re-enter the calling handler.
    QTimer::singleShot(0, job, [job]() {
        job->start();
    });
}

void RemoteView::deleteWalletPasswordForKey(const QString &key)
{
    if (!passwordStorageEnabled()) {
        return;
    }

    // Not in a nested event loop: the caller's view could be deleted while it runs.
    auto *job = new QKeychain::DeletePasswordJob(KEYCHAIN_SERVICE_NAME, qApp);
    job->setKey(key);
    connect(job, &QKeychain::Job::finished, job, [job]() {
        if (job->error() == QKeychain::NoError) {
            qCDebug(KRDC) << "Password delete OK";
        } else {
            qCDebug(KRDC) << "QtKeychain delete error:" << job->errorString();
        }
    });
    job->start();
}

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
    unpressKeys();
    unpressModifiers();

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
            if (event->type() == QEvent::KeyPress && !keyEvent->isAutoRepeat() && m_modifiers.isEmpty()) {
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

        forwardKeyEvent(keyEvent);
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
    if (m_viewOnly) {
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

void RemoteView::forwardKeyEvent(QKeyEvent *event)
{
    const int key = event->key();
    if (isModifierKey(key)) {
        if (event->type() == QEvent::KeyPress) {
            m_modifiers[event->nativeScanCode()] = {key, event->nativeVirtualKey()};
        } else {
            auto pressed = m_modifiers.find(event->nativeScanCode());
            if (pressed == m_modifiers.end()) {
                pressed = std::find_if(m_modifiers.begin(), m_modifiers.end(), [key](const ModifierKey &modifier) {
                    return modifier.synthesized && modifier.key == key;
                });
            }
            if (pressed != m_modifiers.end()) {
                const quint32 scanCode = pressed.key();
                const ModifierKey modifier = *pressed;
                m_modifiers.erase(pressed);
                if (modifier.synthesized) {
                    // Release the key KRDC pressed, which may be the other one of a left/right pair
                    QKeyEvent release(QEvent::KeyRelease, key, event->modifiers(), scanCode, modifier.nativeVirtualKey, 0);
                    handleKeyEvent(&release);
                    return;
                }
            } else {
                unpressModifiers();
            }
        }
    } else if (const quint32 scanCode = event->nativeScanCode()) {
        if (event->type() == QEvent::KeyPress) {
            m_pressedKeys.insert(scanCode, {key, event->nativeVirtualKey()});
        } else if (!m_pressedKeys.remove(scanCode)) {
            // Pressed while focus was elsewhere, such as Enter on the session's tab
            return;
        }
    }

    handleKeyEvent(event);
}

void RemoteView::sendTypedKey(QKeyEvent *event)
{
    if (!keyboardCaptured()) {
        return;
    }
    // The Shift press went to the other widget, so the remote desktop needs its own
    const bool shiftDown = std::ranges::any_of(m_modifiers, [](const ModifierKey &modifier) {
        return modifier.key == Qt::Key_Shift;
    });
    if (event->modifiers().testFlag(Qt::ShiftModifier) && !shiftDown) {
        const NativeKey *shift = nativeKey(Qt::Key_Shift);
        QKeyEvent press(QEvent::KeyPress, Qt::Key_Shift, Qt::ShiftModifier, shift->scanCode, shift->keysym, 0);
        handleKeyEvent(&press);
        m_modifiers[shift->scanCode] = {Qt::Key_Shift, shift->keysym, true};
    }
    forwardKeyEvent(event);
}

void RemoteView::flushPendingHostKey()
{
    if (m_pendingHostKey) {
        const std::unique_ptr<QKeyEvent> hostKey = std::move(m_pendingHostKey);
        forwardKeyEvent(hostKey.get());
    }
}

void RemoteView::localClipboardChanged()
{
    if (m_status != Connected) {
        return;
    }

    if (!hostPreferences()->clipboardSharing()) {
        return;
    }

    if (m_viewOnly) {
        return;
    }

    const QMimeData *data = m_clipboard->mimeData(QClipboard::Clipboard);
    if (!data) {
        return;
    }

    if (m_clipboard->ownsClipboard()) {
        // Set by krdc: relay data from other views, but never echo our own
        const QByteArray source = data->data(QLatin1String(s_clipboardSourceMime));
        if (source.isEmpty() || source.toULongLong() == m_clipboardSourceId) {
            return;
        }
        // Files from another view live on that view's FreeRDP FUSE mount,
        // whose path is fixed per process, so they cannot be relayed. Clear
        // our remote clipboard instead of leaving whatever we relayed last,
        // so a paste there produces nothing rather than stale content.
        if (data->hasUrls()) {
            QMimeData empty;
            empty.setText(QString());
            handleLocalClipboardChanged(&empty);
            return;
        }
    }

    // A change can advertise text yet yield none, e.g. an offer that can no
    // longer be read, and is then followed by the real content. Forwarding it
    // would only clear the remote clipboard.
    if (data->hasText() && data->text().isEmpty() && !data->hasUrls() && !data->hasHtml() && !data->hasImage()) {
        return;
    }

    handleLocalClipboardChanged(data);
}

void RemoteView::remoteClipboardChanged(QMimeData *data)
{
    // Backends may deliver clipboard data from their network thread
    if (QThread::currentThread() != thread()) {
        // Own the data in the functor so it is freed if the view is
        // destroyed before the queued call runs
        QMetaObject::invokeMethod(
            this,
            [this, owned = std::unique_ptr<QMimeData>(data)]() mutable {
                remoteClipboardChanged(owned.release());
            },
            Qt::QueuedConnection);
        return;
    }

    if (!hostPreferences()->clipboardSharing() || m_viewOnly) {
        delete data;
        return;
    }

    // Some servers announce back what the client just sent them. Dropping
    // data that matches what krdc already holds keeps two sessions from
    // relaying the same content to each other forever.
    if (m_clipboard->ownsClipboard()) {
        const QMimeData *current = m_clipboard->mimeData(QClipboard::Clipboard);
        if (current && clipboardFingerprint(current) == clipboardFingerprint(data)) {
            delete data;
            return;
        }
    }

    data->setData(QLatin1String(s_clipboardSourceMime), QByteArray::number(m_clipboardSourceId));
    m_clipboard->setMimeData(data, QClipboard::Clipboard);
}

void RemoteView::unpressKeys()
{
    const auto keys = std::exchange(m_pressedKeys, {});
    for (auto it = keys.cbegin(); it != keys.cend(); ++it) {
        QKeyEvent event(QEvent::KeyRelease, it->key, Qt::NoModifier, it.key(), it->nativeVirtualKey, 0, QString(), false, 1, QInputDevice::primaryKeyboard());
        handleKeyEvent(&event);
    }
}

void RemoteView::unpressModifiers()
{
    const auto modifiers = std::exchange(m_modifiers, {});
    for (auto it = modifiers.cbegin(); it != modifiers.cend(); ++it) {
        QKeyEvent event(QEvent::KeyRelease, it->key, Qt::NoModifier, it.key(), it->nativeVirtualKey, 0, QString(), false, 1, QInputDevice::primaryKeyboard());
        handleKeyEvent(&event);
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

#ifdef USE_SSH_TUNNEL
void RemoteView::readWalletSshPassword(std::function<void(const QString &)> onRead)
{
    readWalletPasswordForKey(QStringLiteral("SSHTUNNEL") + m_url.toDisplayString(QUrl::StripTrailingSlash), std::move(onRead));
}

void RemoteView::saveWalletSshPassword()
{
    saveWalletPasswordForKey(QStringLiteral("SSHTUNNEL") + m_url.toDisplayString(QUrl::StripTrailingSlash), m_sshTunnelThread->password());
}

void RemoteView::sshConfirmHostKey(const QString &host, int port, const QString &fingerprint)
{
    if (!m_sshTunnelThread || sender() != m_sshTunnelThread) {
        return;
    }

    auto *dialog = new QMessageBox(QMessageBox::Warning, i18nc("@title:window", "Verify SSH Host Key"), {}, QMessageBox::Cancel, this);
    dialog->setOption(QMessageBox::Option::DontUseNativeDialog);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setTextFormat(Qt::PlainText);
    dialog->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    dialog->setText(i18nc("@info", "The SSH server %1 on port %2 presented an unknown host key.\n\nFingerprint: %3", host, QString::number(port), fingerprint));
    dialog->setInformativeText(i18nc("@info",
                                     "Compare the fingerprint with one obtained from your server administrator through a trusted channel. "
                                     "If it matches, save the key and continue connecting."));
    const auto *trustButton = dialog->addButton(i18nc("@action:button", "Trust and Connect"), QMessageBox::AcceptRole);
    dialog->setDefaultButton(QMessageBox::Cancel);
    dialog->setEscapeButton(QMessageBox::Cancel);

    const QPointer<SshTunnelThread> tunnel(m_sshTunnelThread);
    connect(tunnel, &QObject::destroyed, dialog, &QObject::deleteLater);
    connect(dialog, &QMessageBox::finished, this, [this, dialog, trustButton, tunnel] {
        if (!tunnel) {
            return;
        }
        if (dialog->clickedButton() == trustButton) {
            tunnel->acceptHostKey();
        } else {
            setCanceledByUser();
            startQuitting();
        }
    });
    dialog->open();
}

void RemoteView::sshRequestPassword(SshTunnelThread::PasswordRequestFlags flags)
{
    if (!m_sshTunnelThread || sender() != m_sshTunnelThread) {
        return;
    }
    qCDebug(KRDC) << "request ssh password";
    m_saveSshPassword = false;

    if ((flags & SshTunnelThread::IgnoreWallet) == SshTunnelThread::IgnoreWallet) {
        askForSshPassword();
        return;
    }
    readWalletSshPassword([this](const QString &walletPassword) {
        if (walletPassword.isNull()) {
            askForSshPassword();
        } else {
            m_sshTunnelThread->setPassword(walletPassword, SshTunnelThread::PasswordFromWallet);
        }
    });
}

void RemoteView::askForSshPassword()
{
    const QPointer<SshTunnelThread> tunnel(m_sshTunnelThread);
    auto *dialog = new KPasswordDialog(this, passwordStorageEnabled() ? KPasswordDialog::ShowKeepPassword : KPasswordDialog::NoFlags);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    initializePasswordDialog(*dialog);
    dialog->setPrompt(i18n("Please enter the SSH password."));

    connect(tunnel, &QObject::destroyed, dialog, &QObject::deleteLater);
    connect(dialog, &QDialog::finished, this, [this, dialog, tunnel](int result) {
        if (!tunnel) {
            return;
        }
        if (result == QDialog::Accepted) {
            m_saveSshPassword = acceptPasswordDialog(*dialog);
            tunnel->setPassword(dialog->password(), SshTunnelThread::PasswordFromDialog);
        } else {
            qCDebug(KRDC) << "ssh password dialog not accepted";
            setCanceledByUser();
            startQuitting();
        }
    });
    dialog->open();
}

void RemoteView::sshErrorMessage(const QString &message, SshTunnelThread::Failure failure)
{
    qCritical(KRDC) << failure << message;

    HostPreferences *prefs = hostPreferences();
    const QString sshPort = QString::number(prefs->sshTunnelPort());
    ConnectionError error =
        ConnectionError::create(ConnectionError::Stage::SshTunnel, i18nc("@label", "The SSH tunnel on port %1 could not be set up.", sshPort), message);
    switch (failure) {
    case SshTunnelThread::Failure::Connect:
        error.title = i18nc("@title connection error", "SSH server not reachable");
        error.message = i18nc("@label", "The SSH server did not accept a connection on port %1.", sshPort);
        error.steps = {
            i18nc("@info", "Make sure the SSH server is running and listens on port %1.", sshPort),
            i18nc("@info", "Check the host name, and that the computer is reachable from this network."),
            i18nc("@info", "Check that no firewall blocks SSH connections."),
        };
        break;
    case SshTunnelThread::Failure::Authentication:
        error.title = i18nc("@title connection error", "SSH login failed");
        error.message = prefs->sshTunnelUserName().isEmpty() ? i18nc("@label", "The SSH server did not accept the login.")
                                                             : i18nc("@label", "The SSH server did not accept the login for “%1”.", prefs->sshTunnelUserName());
        error.steps = {
            i18nc("@info", "Check the SSH user name in the host settings, and the password."),
            i18nc("@info", "If you use key authentication, add the key to your SSH agent with ssh-add, and make sure it is authorized on the server."),
            i18nc("@info", "If the SSH server does not allow password logins, set up key authentication."),
        };
        break;
    case SshTunnelThread::Failure::LocalSocket:
        error.message = i18nc("@label", "No free local port could be opened for the tunnel on this computer.");
        error.steps = {
            i18nc("@info", "Close other applications that open many network connections, then connect again."),
        };
        error.actions = ConnectionError::Retry;
        break;
    case SshTunnelThread::Failure::HostKey:
        error.title = i18nc("@title connection error", "SSH host key verification failed");
        error.message = message;
        error.details.clear();
        error.steps = {i18nc("@info", "Confirm the SSH host key fingerprint with the server administrator before connecting again.")};
        break;
    }
    // Report first: quitting emits disconnected().
    reportError(error);
    startQuitting();
}
#endif

bool RemoteView::isCapsLockEnabled()
{
    return m_modifierKeyInfo->isKeyLatched(Qt::Key_CapsLock) || m_modifierKeyInfo->isKeyLocked(Qt::Key_CapsLock);
}

bool RemoteView::isNumLockEnabled()
{
    return m_modifierKeyInfo->isKeyLatched(Qt::Key_NumLock) || m_modifierKeyInfo->isKeyLocked(Qt::Key_NumLock);
}

bool RemoteView::isScrollLockEnabled()
{
    return m_modifierKeyInfo->isKeyLatched(Qt::Key_ScrollLock) || m_modifierKeyInfo->isKeyLocked(Qt::Key_ScrollLock);
}
