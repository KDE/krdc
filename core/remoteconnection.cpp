/*
    SPDX-FileCopyrightText: 2002-2003 Tim Jansen <tim@tjansen.de>
    SPDX-FileCopyrightText: 2007-2008 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2021 Rafał Lalik <rafallalik@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "remoteconnection.h"
#include "hostsettings.h"
#include "krdc_debug.h"
#include "settings.h"

#include <KLocalizedString>
#include <KModifierKeyInfo>

#include <QClipboard>
#include <QCryptographicHash>
#include <QGuiApplication>
#include <QImage>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QScreen>
#include <QThread>
#include <QTimer>
#include <QWheelEvent>
#include <QWindow>

#include <qt6keychain/keychain.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <ranges>
#include <utility>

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

const RemoteConnection::NativeKey *RemoteConnection::nativeKey(Qt::Key key)
{
    static constexpr NativeKey keys[] = {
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

bool RemoteConnection::usKeyboardKey(char32_t character, NativeKey *key, bool *shift)
{
    // Characters of each key row, without and with Shift, and the evdev code of its first key
    static constexpr struct {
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

void RemoteConnection::sendKeys(const QList<NativeKey> &keys)
{
    if (!acceptsInput()) {
        return;
    }

    Qt::KeyboardModifiers modifiers;
    for (const NativeKey &key : keys) {
        modifiers |= key.modifier;
        QKeyEvent event(QEvent::KeyPress, key.key, modifiers, key.scanCode, key.keysym, 0);
        handleKeyEvent(&event);
    }
    for (const NativeKey &key : keys | std::views::reverse) {
        QKeyEvent event(QEvent::KeyRelease, key.key, modifiers, key.scanCode, key.keysym, 0);
        handleKeyEvent(&event);
        modifiers &= ~key.modifier;
    }
}

// Tags clipboard data krdc sets with the connection that received it
static constexpr const char s_clipboardSourceMime[] = "application/x-krdc-source-view";

static constexpr QLatin1StringView KEYCHAIN_SERVICE_NAME{"KRDC"};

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

RemoteConnection::RemoteConnection()
    : m_clipboard(QGuiApplication::clipboard())
    , m_modifierKeyInfo(new KModifierKeyInfo(this))
{
    // Servers and remote applications drop keys that arrive in a burst
    m_typingTimer.setSingleShot(true);
    m_typingTimer.setInterval(typingInterval);
    connect(&m_typingTimer, &QTimer::timeout, this, &RemoteConnection::typeNextCharacter);

    static std::atomic<quint64> clipboardSourceCounter{0};
    m_clipboardSourceId = ++clipboardSourceCounter;
    connect(m_clipboard, &QClipboard::dataChanged, this, &RemoteConnection::localClipboardChanged);
    connect(qGuiApp, &QGuiApplication::focusWindowChanged, this, [this](QWindow *window) {
        // An offer can become readable only after the application is focused. dataChanged
        // arrived while it was not, so pick it up now.
        if (window && m_clipboardRetryPending) {
            QTimer::singleShot(0, this, [this] {
                if (m_clipboardRetryPending) {
                    localClipboardChanged();
                }
            });
        }
    });
}

void RemoteConnection::setLocalDisplay(std::function<LocalDisplay()> localDisplay)
{
    m_localDisplay = std::move(localDisplay);
}

RemoteConnection::LocalDisplay RemoteConnection::localDisplay() const
{
    if (m_localDisplay) {
        return m_localDisplay();
    }
    QScreen *screen = QGuiApplication::primaryScreen();
    return screen ? LocalDisplay{screen, screen->size(), screen->devicePixelRatio()} : LocalDisplay{};
}

RemoteConnection::RemoteStatus RemoteConnection::status() const
{
    return m_status;
}

void RemoteConnection::reportError(const ConnectionError &error)
{
    qCWarning(KRDC) << "Connection error at stage" << ConnectionError::stageName(error.stage) << ":" << error.message << error.details;
    Q_EMIT connectionError(error);
}

void RemoteConnection::setCanceledByUser()
{
    m_canceledByUser = true;
}

bool RemoteConnection::canceledByUser() const
{
    return m_canceledByUser;
}

ConnectionError::Stage RemoteConnection::stageForCurrentStatus() const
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

void RemoteConnection::setStatus(RemoteStatus s)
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

bool RemoteConnection::supportsScaling() const
{
    return false;
}

bool RemoteConnection::supportsLocalCursor() const
{
    return false;
}

bool RemoteConnection::supportsViewOnly() const
{
    return false;
}

bool RemoteConnection::supportsClipboardSharing() const
{
    return false;
}

QSize RemoteConnection::framebufferSize() const
{
    return QSize();
}

void RemoteConnection::withFramebuffer(const std::function<void(const QImage &)> & /*use*/)
{
}

void RemoteConnection::sendKeyCombination(QKeyCombination combination)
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

void RemoteConnection::typeText(const QString &text)
{
    const bool wasTyping = isTyping();
    m_typingQueue.append(text.toUcs4());
    if (!wasTyping && isTyping()) {
        Q_EMIT typingStarted();
        typeNextCharacter();
    }
}

bool RemoteConnection::isTyping() const
{
    return !m_typingQueue.isEmpty();
}

void RemoteConnection::stopTyping()
{
    if (!isTyping()) {
        return;
    }
    m_typingQueue.clear();
    m_typingTimer.stop();
    Q_EMIT typingFinished(std::exchange(m_typingSkipped, 0));
}

void RemoteConnection::typeNextCharacter()
{
    if (!acceptsInput()) {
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

bool RemoteConnection::typeCharacter(char32_t character)
{
    NativeKey key;
    bool shift;
    if (!usKeyboardKey(character, &key, &shift)) {
        return false;
    }
    sendKeys(shift ? QList<NativeKey>{*nativeKey(Qt::Key_Shift), key} : QList<NativeKey>{key});
    return true;
}

QString RemoteConnection::host() const
{
    return m_host;
}

void RemoteConnection::startQuitting()
{
    if (m_quitting) {
        return;
    }
    m_quitting = true;

    m_onLogin = nullptr;
    m_onLoginRefused = nullptr;
    Q_EMIT quitting();

    releaseKeys();
    startQuittingConnection();

#ifdef USE_SSH_TUNNEL
    if (m_sshTunnelThread) {
        delete m_sshTunnelThread;
        m_sshTunnelThread = nullptr;
    }
#endif
}

void RemoteConnection::cancel()
{
    setCanceledByUser();
    startQuitting();
}

bool RemoteConnection::isQuitting() const
{
    return m_quitting;
}

int RemoteConnection::port() const
{
    return m_port;
}

bool RemoteConnection::start()
{
#ifdef USE_SSH_TUNNEL
    const HostSettings *prefs = hostSettings();
    if (prefs->useSshTunnel()) {
        Q_ASSERT(!m_sshTunnelThread);

        m_sshTunnelThread = new SshTunnelThread(m_host.toUtf8(),
                                                m_port,
                                                /* tunnelPort */ 0,
                                                prefs->sshTunnelPort(),
                                                prefs->sshTunnelUserName().toUtf8(),
                                                prefs->useSshTunnelLoopback());
        connect(m_sshTunnelThread, &SshTunnelThread::hostKeyConfirmationRequested, this, &RemoteConnection::confirmSshHostKey, Qt::QueuedConnection);
        connect(m_sshTunnelThread, &SshTunnelThread::passwordRequest, this, &RemoteConnection::requestSshPassword, Qt::QueuedConnection);
        connect(m_sshTunnelThread, &SshTunnelThread::errorMessage, this, &RemoteConnection::handleSshError);

        m_host = QStringLiteral("127.0.0.1");

        connect(m_sshTunnelThread, &SshTunnelThread::listenReady, this, [this] {
            if (!m_sshTunnelThread) {
                return; // quit after the tunnel's thread queued this
            }
            if (m_saveSshPassword) {
                m_saveSshPassword = false;
                saveWalletPasswordForKey(sshPasswordKey(), m_sshTunnelThread->password());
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

void RemoteConnection::updateConfiguration()
{
}

bool RemoteConnection::viewOnly() const
{
    return m_viewOnly;
}

void RemoteConnection::setViewOnly(bool viewOnly)
{
    if (m_viewOnly == viewOnly) {
        return;
    }
    m_viewOnly = viewOnly;
    if (viewOnly) {
        releaseKeys();
    }
    Q_EMIT viewOnlyChanged(viewOnly);
}

bool RemoteConnection::acceptsInput() const
{
    return m_status == Connected && !m_viewOnly;
}

QUrl RemoteConnection::url() const
{
    return m_url;
}

bool RemoteConnection::passwordStorageEnabled() const
{
    return Settings::walletSupport();
}

void RemoteConnection::requestLogin(LoginRequest request, std::function<void(const Login &login, bool savePassword)> onLogin, std::function<void()> onRefused)
{
    request.canSavePassword = request.canSavePassword && passwordStorageEnabled();
    request.savePassword = request.canSavePassword && (request.savePassword || hostSettings()->walletSupport());
    m_canSavePassword = request.canSavePassword;
    m_onLogin = std::move(onLogin);
    m_onLoginRefused = onRefused ? std::move(onRefused) : [this] {
        cancel();
    };
    Q_EMIT loginRequested(request);
}

void RemoteConnection::provideLogin(const Login &login, bool savePassword)
{
    if (!m_onLogin) {
        return;
    }
    // Without a choice, keep the host's preferred default.
    if (m_canSavePassword) {
        hostSettings()->setWalletSupport(savePassword);
    }
    m_onLoginRefused = nullptr;
    std::exchange(m_onLogin, nullptr)(login, m_canSavePassword && savePassword);
}

void RemoteConnection::refuseLogin()
{
    if (!m_onLoginRefused) {
        return;
    }
    m_onLogin = nullptr;
    std::exchange(m_onLoginRefused, nullptr)();
}

void RemoteConnection::readWalletPassword(std::function<void(const QString &)> onRead)
{
    readWalletPasswordForKey(m_url.toDisplayString(QUrl::StripTrailingSlash), std::move(onRead));
}

void RemoteConnection::saveWalletPassword(const QString &password)
{
    saveWalletPasswordForKey(m_url.toDisplayString(QUrl::StripTrailingSlash), password);
}

void RemoteConnection::deleteWalletPassword()
{
    deleteWalletPasswordForKey(m_url.toDisplayString(QUrl::StripTrailingSlash));
}

void RemoteConnection::readWalletPasswordForKey(const QString &key, std::function<void(const QString &)> onRead)
{
    if (!passwordStorageEnabled()) {
        onRead(QString());
        return;
    }

    // Not a child of the connection: QtKeychain backends may not support deleting a running job.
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

void RemoteConnection::saveWalletPasswordForKey(const QString &key, const QString &password, std::function<void()> onSaved)
{
    if (!passwordStorageEnabled() || password.isEmpty()) {
        return;
    }

    // Let an authenticated credential finish saving even if its connection is closed.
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

void RemoteConnection::deleteWalletPasswordForKey(const QString &key)
{
    if (!passwordStorageEnabled()) {
        return;
    }

    // Not in a nested event loop: the caller could be deleted while it runs.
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

void RemoteConnection::sendKeyEvent(QKeyEvent *event)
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

void RemoteConnection::sendTypedKey(QKeyEvent *event)
{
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
    sendKeyEvent(event);
}

void RemoteConnection::releaseKeys()
{
    unpressKeys();
    unpressModifiers();
}

void RemoteConnection::sendPointerEvent(const QSinglePointEvent *event, const QPointF &position)
{
    if (event->type() == QEvent::Wheel) {
        const auto *wheel = static_cast<const QWheelEvent *>(event);
        QWheelEvent remoteEvent(position,
                                wheel->globalPosition(),
                                wheel->pixelDelta(),
                                wheel->angleDelta(),
                                wheel->buttons(),
                                wheel->modifiers(),
                                wheel->phase(),
                                wheel->inverted());
        sendWheelEvent(&remoteEvent);
    } else {
        QMouseEvent remoteEvent(event->type(), position, event->globalPosition(), event->button(), event->buttons(), event->modifiers());
        sendMouseEvent(&remoteEvent);
    }
}

bool RemoteConnection::hasPressedModifiers() const
{
    return !m_modifiers.isEmpty();
}

void RemoteConnection::localClipboardChanged()
{
    m_clipboardRetryPending = false;

    if (m_status != Connected) {
        return;
    }

    if (!hostSettings()->clipboardSharing()) {
        return;
    }

    if (m_viewOnly) {
        return;
    }

    const QMimeData *data = m_clipboard->mimeData(QClipboard::Clipboard);
    if (!data) {
        m_clipboardRetryPending = true;
        return;
    }

    if (m_clipboard->ownsClipboard()) {
        // Set by krdc: relay data from other connections, but never echo our own
        const QByteArray source = data->data(QLatin1String(s_clipboardSourceMime));
        if (source.isEmpty() || source.toULongLong() == m_clipboardSourceId) {
            return;
        }
        // Files from another connection live on its FreeRDP FUSE mount,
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
    // would only clear the remote clipboard. The same applies while an offer
    // has no usable formats at all; it may be filled in once we are focused.
    const bool hasOtherContent = data->hasUrls() || data->hasHtml() || data->hasImage();
    if (!hasOtherContent && (!data->hasText() || data->text().isEmpty())) {
        m_clipboardRetryPending = true;
        return;
    }

    handleLocalClipboardChanged(data);
}

void RemoteConnection::remoteClipboardChanged(QMimeData *data)
{
    // Backends may deliver clipboard data from their network thread
    if (QThread::currentThread() != thread()) {
        // Own the data in the functor so it is freed if the connection is
        // destroyed before the queued call runs
        QMetaObject::invokeMethod(
            this,
            [this, owned = std::unique_ptr<QMimeData>(data)]() mutable {
                remoteClipboardChanged(owned.release());
            },
            Qt::QueuedConnection);
        return;
    }

    if (!hostSettings()->clipboardSharing() || m_viewOnly) {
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

void RemoteConnection::unpressKeys()
{
    const auto keys = std::exchange(m_pressedKeys, {});
    for (auto it = keys.cbegin(); it != keys.cend(); ++it) {
        QKeyEvent event(QEvent::KeyRelease, it->key, Qt::NoModifier, it.key(), it->nativeVirtualKey, 0, QString(), false, 1, QInputDevice::primaryKeyboard());
        handleKeyEvent(&event);
    }
}

void RemoteConnection::unpressModifiers()
{
    const auto modifiers = std::exchange(m_modifiers, {});
    for (auto it = modifiers.cbegin(); it != modifiers.cend(); ++it) {
        QKeyEvent event(QEvent::KeyRelease, it->key, Qt::NoModifier, it.key(), it->nativeVirtualKey, 0, QString(), false, 1, QInputDevice::primaryKeyboard());
        handleKeyEvent(&event);
    }
}

#ifdef USE_SSH_TUNNEL
QString RemoteConnection::sshPasswordKey() const
{
    return QStringLiteral("SSHTUNNEL") + m_url.toDisplayString(QUrl::StripTrailingSlash);
}

void RemoteConnection::confirmSshHostKey(const QString &host, int port, const QString &fingerprint)
{
    if (!m_sshTunnelThread || sender() != m_sshTunnelThread) {
        return;
    }
    Q_EMIT sshHostKeyConfirmationRequested(host, port, fingerprint);
}

void RemoteConnection::acceptSshHostKey()
{
    if (m_sshTunnelThread) {
        m_sshTunnelThread->acceptHostKey();
    }
}

void RemoteConnection::requestSshPassword(SshTunnelThread::PasswordRequestFlags flags)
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
    readWalletPasswordForKey(sshPasswordKey(), [this](const QString &walletPassword) {
        if (walletPassword.isNull()) {
            askForSshPassword();
        } else {
            m_sshTunnelThread->setPassword(walletPassword, SshTunnelThread::PasswordFromWallet);
        }
    });
}

void RemoteConnection::askForSshPassword()
{
    LoginRequest request;
    request.prompt = i18n("Please enter the SSH password.");
    requestLogin(request, [this](const Login &login, bool savePassword) {
        m_saveSshPassword = savePassword;
        m_sshTunnelThread->setPassword(login.password, SshTunnelThread::PasswordFromDialog);
    });
}

void RemoteConnection::handleSshError(const QString &message, SshTunnelThread::Failure failure)
{
    qCritical(KRDC) << failure << message;

    const HostSettings *prefs = hostSettings();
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

bool RemoteConnection::isCapsLockEnabled() const
{
    return m_modifierKeyInfo->isKeyLatched(Qt::Key_CapsLock) || m_modifierKeyInfo->isKeyLocked(Qt::Key_CapsLock);
}

bool RemoteConnection::isNumLockEnabled() const
{
    return m_modifierKeyInfo->isKeyLatched(Qt::Key_NumLock) || m_modifierKeyInfo->isKeyLocked(Qt::Key_NumLock);
}

bool RemoteConnection::isScrollLockEnabled() const
{
    return m_modifierKeyInfo->isKeyLatched(Qt::Key_ScrollLock) || m_modifierKeyInfo->isKeyLocked(Qt::Key_ScrollLock);
}
