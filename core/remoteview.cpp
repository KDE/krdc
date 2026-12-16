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

#include <atomic>
#include <memory>
#include <utility>

#ifdef HAVE_WAYLAND
#include "waylandinhibition_p.h"
#endif

#ifdef USE_SSH_TUNNEL
#include <KLocalizedString>
#endif

#include "hostpreferences.h"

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
    , m_grabAllKeys(false)
    , m_scale(false)
    , m_keyboardIsGrabbed(false)
    , m_factor(0.)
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

    static std::atomic<quint64> clipboardSourceCounter{0};
    m_clipboardSourceId = ++clipboardSourceCounter;

    m_clipboard = QApplication::clipboard();
    connect(m_clipboard, &QClipboard::dataChanged, this, &RemoteView::localClipboardChanged);

    m_modifierKeyInfo = new KModifierKeyInfo(this);

#ifdef HAVE_WAYLAND
    if (qGuiApp->platformName() == QLatin1String("wayland")) {
        m_inhibition.reset(new WaylandInhibition(window()->windowHandle()));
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

RemoteView::RemoteStatus RemoteView::status()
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

QString RemoteView::host()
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

bool RemoteView::isQuitting()
{
    return false;
}

int RemoteView::port()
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
        connect(m_sshTunnelThread, &SshTunnelThread::passwordRequest, this, &RemoteView::sshRequestPassword, Qt::BlockingQueuedConnection);
        connect(m_sshTunnelThread, &SshTunnelThread::errorMessage, this, &RemoteView::sshErrorMessage);

        m_host = QStringLiteral("127.0.0.1");

        connect(m_sshTunnelThread, &SshTunnelThread::listenReady, this, [this] {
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
}

void RemoteView::keyEvent(QKeyEvent *)
{
}

bool RemoteView::viewOnly()
{
    return m_viewOnly;
}

void RemoteView::setViewOnly(bool viewOnly)
{
    m_viewOnly = viewOnly;

    if (viewOnly) {
        setCursor(localDefaultCursor());
    } else {
        showLocalCursor(m_localCursorState);
    }
}

bool RemoteView::grabAllKeys()
{
    return m_grabAllKeys;
}

void RemoteView::setGrabAllKeys(bool grabAllKeys)
{
    m_grabAllKeys = grabAllKeys;

    if (grabAllKeys) {
        m_keyboardIsGrabbed = true;
        grabKeyboard();
    } else if (m_keyboardIsGrabbed) {
        releaseKeyboard();
    }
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

void RemoteView::setScaleFactor(float factor)
{
    m_factor = factor;
}

void RemoteView::switchFullscreen(bool on)
{
    Q_UNUSED(on);
#ifdef HAVE_WAYLAND
    // fullscreen mode moves the widget to a temporary window, reinitialize inhibitor
    if (qGuiApp->platformName() == QLatin1String("wayland")) {
        m_inhibition.reset(new WaylandInhibition(window()->windowHandle()));
    }
#endif
}

void RemoteView::setFullscreenMinimized(bool minimized)
{
    Q_UNUSED(minimized);
}

void RemoteView::scaleResize(int, int)
{
}

QUrl RemoteView::url()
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

QString RemoteView::readWalletPassword(bool fromUserNameOnly)
{
    return readWalletPasswordForKey(fromUserNameOnly ? m_url.userName() : m_url.toDisplayString(QUrl::StripTrailingSlash));
}

void RemoteView::saveWalletPassword(const QString &password, bool fromUserNameOnly)
{
    saveWalletPasswordForKey(fromUserNameOnly ? m_url.userName() : m_url.toDisplayString(QUrl::StripTrailingSlash), password);
}

void RemoteView::deleteWalletPassword(bool fromUserNameOnly)
{
    deleteWalletPasswordForKey(fromUserNameOnly ? m_url.userName() : m_url.toDisplayString(QUrl::StripTrailingSlash));
}

QString RemoteView::readWalletPasswordForKey(const QString &key)
{
    if (!passwordStorageEnabled()) {
        return {};
    }

    QKeychain::ReadPasswordJob job(KEYCHAIN_SERVICE_NAME);
    job.setAutoDelete(false);
    job.setKey(key);
    QEventLoop loop;
    job.connect(&job, &QKeychain::Job::finished, &loop, &QEventLoop::quit);

    window()->setDisabled(true); // WORKAROUND: disable inputs so users cannot close the current tab (see #181230)
    job.start();
    loop.exec();
    window()->setDisabled(false);

    switch (job.error()) {
    case QKeychain::NoError:
        qCDebug(KRDC) << "Password read OK";
        return job.textData();
        break;
    case QKeychain::EntryNotFound:
        qCDebug(KRDC) << "Password not found";
        break;
    default:
        qCDebug(KRDC) << "QtKeychain read error:" << job.errorString();
        break;
    }

    return QString();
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
    if (m_grabAllKeys) {
        m_keyboardIsGrabbed = true;
        grabKeyboard();
    }

    QWidget::focusInEvent(event);
}

void RemoteView::focusOutEvent(QFocusEvent *event)
{
    if (m_grabAllKeys || m_keyboardIsGrabbed) {
        m_keyboardIsGrabbed = false;
        releaseKeyboard();
    }

    unpressModifiers();

    QWidget::focusOutEvent(event);
}

bool RemoteView::event(QEvent *event)
{
    switch (event->type()) {
    case QEvent::KeyPress:
    case QEvent::KeyRelease: {
        auto keyEvent = static_cast<QKeyEvent *>(event);
        auto key = keyEvent->key();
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
            if (event->type() == QEvent::KeyPress) {
                ModifierKey modifierToAdd = {keyEvent->nativeScanCode(), keyEvent->nativeVirtualKey()};
                m_modifiers[key] = modifierToAdd;
            } else if (m_modifiers.contains(key)) {
                m_modifiers.remove(key);
            } else {
                unpressModifiers();
            }
            break;
        default:
            break;
        }

        handleKeyEvent(keyEvent);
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
    if (m_viewOnly) {
        if (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease || event->type() == QEvent::MouseButtonDblClick
            || event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease || event->type() == QEvent::Wheel
            || event->type() == QEvent::MouseMove) {
            return true;
        }
    } else if (m_grabAllKeys && event->type() == QEvent::ShortcutOverride) {
        event->accept();
        return true;
    }

    return QWidget::eventFilter(obj, event);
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

void RemoteView::unpressModifiers()
{
    for (auto it = m_modifiers.begin(); it != m_modifiers.end(); ++it) {
        ModifierKey modifierToUnpress = it.value();
        QKeyEvent *event = new QKeyEvent(QEvent::KeyRelease,
                                         it.key(),
                                         Qt::NoModifier,
                                         modifierToUnpress.nativeScanCode,
                                         modifierToUnpress.nativeVirtualKey,
                                         0,
                                         QString(),
                                         false,
                                         1,
                                         QInputDevice::primaryKeyboard());
        handleKeyEvent(event);
    }
    m_modifiers.clear();
}

void RemoteView::grabKeyboard()
{
    QWidget::grabKeyboard();
#ifdef HAVE_WAYLAND
    if (qGuiApp->platformName() == QLatin1String("wayland")) {
        m_inhibition->enableInhibition();
    }
#endif
}

void RemoteView::releaseKeyboard()
{
#ifdef HAVE_WAYLAND
    if (qGuiApp->platformName() == QLatin1String("wayland")) {
        m_inhibition->disableInhibition();
    }
#endif
    QWidget::releaseKeyboard();
}

#ifdef USE_SSH_TUNNEL
QString RemoteView::readWalletSshPassword()
{
    return readWalletPasswordForKey(QStringLiteral("SSHTUNNEL") + m_url.toDisplayString(QUrl::StripTrailingSlash));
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
    qCDebug(KRDC) << "request ssh password";
    m_saveSshPassword = false;

    if ((flags & SshTunnelThread::IgnoreWallet) != SshTunnelThread::IgnoreWallet) {
        const QString walletPassword = readWalletSshPassword();

        if (!walletPassword.isNull()) {
            m_sshTunnelThread->setPassword(walletPassword, SshTunnelThread::PasswordFromWallet);
            return;
        }
    }

    KPasswordDialog dialog(this, passwordStorageEnabled() ? KPasswordDialog::ShowKeepPassword : KPasswordDialog::NoFlags);
    initializePasswordDialog(dialog);
    dialog.setPrompt(i18n("Please enter the SSH password."));
    if (dialog.exec() == KPasswordDialog::Accepted) {
        m_saveSshPassword = acceptPasswordDialog(dialog);
        m_sshTunnelThread->setPassword(dialog.password(), SshTunnelThread::PasswordFromDialog);
    } else {
        qCDebug(KRDC) << "ssh password dialog not accepted";
        m_sshTunnelThread->userCanceledPasswordRequest();
        setCanceledByUser();
        // We need to use a single shot because otherwise startQuitting deletes the thread
        // but we're here from a blocked queued connection and thus we deadlock
        QTimer::singleShot(0, this, &RemoteView::startQuitting);
    }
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
