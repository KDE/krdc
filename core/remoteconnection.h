/*
    SPDX-FileCopyrightText: 2002-2003 Tim Jansen <tim@tjansen.de>
    SPDX-FileCopyrightText: 2007-2008 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2021 Rafał Lalik <rafallalik@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef REMOTECONNECTION_H
#define REMOTECONNECTION_H

#include "connectionerror.h"
#include "krdccore_export.h"

#include <QHash>
#include <QMap>
#include <QObject>
#include <QSize>
#include <QTimer>
#include <QUrl>

#include <chrono>
#include <functional>

#if defined(LIBSSH_FOUND)
#define USE_SSH_TUNNEL
#include "sshtunnelthread.h"
#endif

class HostSettings;
class KModifierKeyInfo;
class QClipboard;
class QCursor;
class QImage;
class QKeyEvent;
class QMimeData;
class QMouseEvent;
class QRegion;
class QScreen;
class QSinglePointEvent;
class QWheelEvent;

/**
 * A connection to a remote desktop: its status, logins, input, clipboard and framebuffer.
 * Implement this to add another protocol.
 *
 * It has no user interface and works without one. A RemoteView displays it, and asks the user
 * for what the connection needs. Positions and sizes are in pixels of the remote framebuffer.
 */
class KRDCCORE_EXPORT RemoteConnection : public QObject
{
    Q_OBJECT

public:
    /**
     * State of the connection. The state of the connection is returned
     * by @ref RemoteConnection::status().
     *
     * Not every state transition is allowed. You are only allowed to transition
     * a state to the following state, with three exceptions:
     * @li You can move from every state directly to Disconnected
     * @li You can move from every state except Disconnected to
     *     Disconnecting
     * @li You can move from Disconnected to Connecting
     *
     * @ref RemoteConnection::setStatus() will follow this rules for you.
     * (If you add/remove a state here, you must adapt it)
     */

    enum RemoteStatus {
        Connecting = 0,
        Authenticating = 1,
        Preparing = 2,
        Connected = 3,
        Disconnecting = -1,
        Disconnected = -2,
    };
    Q_ENUM(RemoteStatus)

    struct Login {
        QString user;
        QString domain;
        QString password;
    };

    /** What to ask the user for. @see loginRequested() */
    struct LoginRequest {
        QString prompt;
        QString error; ///< Why the previous login failed, if it should be shown
        bool needsUser = false;
        bool needsDomain = false;
        bool canSavePassword = true; ///< Always false while password storage is off
        bool savePassword = false; ///< Initial choice
        Login login; ///< Initial values
    };

    /** Where the remote desktop is shown, for the protocols that size it to fit. */
    struct LocalDisplay {
        QScreen *screen = nullptr;
        QSize availableSize; ///< In device independent pixels, empty if unknown
        qreal devicePixelRatio = 1.0;
    };

    /** Sets where to get the current local display from. The default is the whole primary screen. */
    void setLocalDisplay(std::function<LocalDisplay()> localDisplay);
    LocalDisplay localDisplay() const;

    /** Whether the remote desktop can be displayed at another size. The default is false. */
    virtual bool supportsScaling() const;

    /** Whether the protocol knows about local cursors. The default is false. @see RemoteView::LocalCursorState */
    virtual bool supportsLocalCursor() const;

    /** Whether the protocol supports the view only mode. The default is false. */
    virtual bool supportsViewOnly() const;

    /** Whether the protocol supports clipboard sharing. The default is false. */
    virtual bool supportsClipboardSharing() const;

    /** Whether all input is ignored. */
    bool viewOnly() const;
    /** Releases the keys that are down when it turns input off. */
    void setViewOnly(bool viewOnly);
    /** Whether input reaches the remote desktop: true while connected and not view only. */
    bool acceptsInput() const;

    /**
     * Returns the size of the remote framebuffer, empty if it is not known.
     * @see framebufferResized()
     */
    virtual QSize framebufferSize() const;

    /**
     * Calls @p use with the current framebuffer, or not at all if there is nothing to show.
     * The image is only valid during the call.
     */
    virtual void withFramebuffer(const std::function<void(const QImage &)> &use);

    /**
     * Sends a key, and keeps track of it to release it later.
     * The scan code has to be an XKB keycode, and the virtual key an X11 keysym.
     */
    void sendKeyEvent(QKeyEvent *event);

    /**
     * Sends a key typed on another widget. Presses Shift on the remote desktop if the key was
     * typed with it.
     */
    void sendTypedKey(QKeyEvent *event);

    /** Releases all keys that are down on the remote desktop. */
    void releaseKeys();

    bool hasPressedModifiers() const;

    /** Sends a mouse or wheel event at @p position, in framebuffer pixels, instead of its own. */
    void sendPointerEvent(const QSinglePointEvent *event, const QPointF &position);
    /** Sends a mouse event, whose position is in framebuffer pixels. */
    virtual void sendMouseEvent(QMouseEvent *event) = 0;
    /** Sends a wheel event, whose position is in framebuffer pixels. */
    virtual void sendWheelEvent(QWheelEvent *event) = 0;

    /**
     * Sends a combination this computer would otherwise handle, such as Ctrl+Alt+Del.
     * Supports Delete, Print and F1 to F12.
     */
    void sendKeyCombination(QKeyCombination combination);

    /**
     * Types @p text as if on a keyboard, for places where pasting does not work.
     * \n presses Enter and \t Tab. typingFinished() follows the last character.
     */
    void typeText(const QString &text);
    bool isTyping() const;
    /** Drops the text typeText() has yet to type. */
    void stopTyping();
    static constexpr std::chrono::milliseconds typingInterval{12};

    /**
     * Start connecting. Must not block.
     * @return true if successful (so far), false
     *         otherwise
     * @see disconnected()
     * @see connectionError()
     * @see statusChanged()
     */
    bool start();

    /**
     * Initiate the disconnection. This doesn't need to happen
     * immediately. The call must not block.
     * @see isQuitting()
     */
    void startQuitting();

    /**
     * Checks whether the connection is currently quitting.
     * @return true if it is quitting
     * @see startQuitting()
     * @see setStatus()
     */
    bool isQuitting() const;

    /** Quits because the user canceled a prompt, so no error is shown. */
    void cancel();
    /** Whether the user canceled a prompt. */
    bool canceledByUser() const;

    /** Answers loginRequested(). Ignored if there is no open request. */
    void provideLogin(const Login &login, bool savePassword);
    /** Refuses loginRequested(). Ignored if there is no open request. */
    void refuseLogin();

#ifdef USE_SSH_TUNNEL
    /** Answers sshHostKeyConfirmationRequested(). To refuse, call cancel(). */
    void acceptSshHostKey();
#endif

    /**
     * @return the host to connect to
     */
    QString host() const;

    /**
     * @return the port to connect to
     */
    int port() const;

    /**
     * @return the current url
     */
    QUrl url() const;

    /**
     * Returns the current status of the connection.
     * @return the status of the connection
     * @see setStatus()
     */
    RemoteStatus status() const;

    /**
     * Returns the settings of this connection's host.
     */
    virtual HostSettings *hostSettings() = 0;

    /**
     * Called when the configuration is changed.
     * The default implementation does nothing.
     */
    virtual void updateConfiguration();

    /**
     * @return status of the caps lock key
     */
    bool isCapsLockEnabled() const;
    /**
     * @return status of the num lock key
     */
    bool isNumLockEnabled() const;
    /**
     * @return status of the scroll lock key
     */
    bool isScrollLockEnabled() const;

    /**
     * Updates the local clipboard with content from the remote desktop. Can be called from any thread.
     * Ownership of the data is transferred to the clipboard.
     */
    void remoteClipboardChanged(QMimeData *data);

Q_SIGNALS:
    /** Emitted when the size of the remote framebuffer changed, or is known for the first time. */
    void framebufferResized();

    /** Emitted when @p region of the framebuffer has new content. */
    void framebufferUpdated(const QRegion &region);

    /** Emitted when the remote desktop changes the shape of its cursor. */
    void cursorChanged(const QCursor &cursor);

    /** Emitted when quitting starts. Open prompts need no answer anymore. */
    void quitting();

    /**
     * Emitted when the connection ended without error.
     */
    void disconnected();

    /**
     * Emitted when connecting failed or an established connection ended.
     * The connection may still be alive; the application closes it.
     */
    void connectionError(const ConnectionError &error);

    /**
     * Emitted when the status of the connection changed.
     * @param s the new status
     */
    void statusChanged(RemoteConnection::RemoteStatus s);

    void viewOnlyChanged(bool viewOnly);

    /** Answer with provideLogin() or refuseLogin(). */
    void loginRequested(const RemoteConnection::LoginRequest &request);

#ifdef USE_SSH_TUNNEL
    /** The SSH server's host key is unknown. Answer with acceptSshHostKey() or cancel(). */
    void sshHostKeyConfirmationRequested(const QString &host, int port, const QString &fingerprint);
#endif

    void typingStarted();

    /**
     * Emitted when typeText() has typed everything queued, or stopped.
     * @param skipped the number of characters that could not be typed
     */
    void typingFinished(int skipped);

protected:
    RemoteConnection();

    /** A key as Qt reports it on X11 and Wayland. */
    struct NativeKey {
        Qt::Key key = Qt::Key_unknown;
        quint32 scanCode = 0; // XKB keycode (evdev + 8)
        quint32 keysym = 0; // X11 keysym
        Qt::KeyboardModifier modifier = Qt::NoModifier; // for modifier keys
    };
    /** Finds the US keyboard key for @p character and whether it needs Shift. */
    static bool usKeyboardKey(char32_t character, NativeKey *key, bool *shift);
    /** Presses @p keys in order and releases them in reverse. */
    void sendKeys(const QList<NativeKey> &keys);
    /**
     * Types one character of @ref typeText(), returning false if it cannot. The
     * default presses US keyboard keys: ASCII only, and the remote must use that layout.
     */
    virtual bool typeCharacter(char32_t character);

    /** Starts connecting, after setting the status to Connecting. */
    virtual bool startConnection() = 0;
    /** Ends the connection. Called once, after the keys that are down were released. */
    virtual void startQuittingConnection() = 0;

    virtual void handleKeyEvent(QKeyEvent *event) = 0;
    virtual void handleLocalClipboardChanged(const QMimeData *data) = 0;

    /**
     * Set the status of the connection.
     * Emits a statusChanged() signal.
     * Note that the states need to be set in a certain order,
     * see @ref RemoteStatus. setStatus() will try to do this
     * transition automatically, so if you are in Connecting
     * and call setStatus(Preparing), setStatus() will
     * emit a Authenticating and then Preparing.
     * If you transition backwards, it will emit a
     * Disconnected before doing the transition.
     * @param s the new status
     */
    void setStatus(RemoteStatus s);

    /** Emits connectionError(). */
    void reportError(const ConnectionError &error);

    /** Call before quitting because the user ended the session, so no error is shown. */
    void setCanceledByUser();

    /** Best guess of the failing stage from the current status. */
    ConnectionError::Stage stageForCurrentStatus() const;

    /**
     * Asks the user with loginRequested(). @p onLogin gets the answer and whether to save the password.
     * If the user refuses, @p onRefused runs, or the connection quits without one.
     * Neither runs once the connection is quitting.
     */
    void requestLogin(LoginRequest request, std::function<void(const Login &login, bool savePassword)> onLogin, std::function<void()> onRefused = {});

    bool passwordStorageEnabled() const;
    void readWalletPassword(std::function<void(const QString &)> onRead);
    void saveWalletPassword(const QString &password);
    void deleteWalletPassword();
    // Reads asynchronously. onRead gets a null string if there is no saved password, and does not run
    // once the connection is quitting. Without password storage it runs before this returns.
    void readWalletPasswordForKey(const QString &key, std::function<void(const QString &)> onRead);
    // Writes asynchronously. onSaved runs only on success while this connection still exists.
    void saveWalletPasswordForKey(const QString &key, const QString &password, std::function<void()> onSaved = {});
    void deleteWalletPasswordForKey(const QString &key);

    QString m_host;
    int m_port = 0;
    QUrl m_url;

private:
    // The keys sendKeyCombination() can press
    static const NativeKey *nativeKey(Qt::Key key);
    // Releases keys other than modifiers that are still down on the remote desktop
    void unpressKeys();
    void unpressModifiers();
    void typeNextCharacter();
    void localClipboardChanged();

    RemoteStatus m_status = Disconnected;
    bool m_quitting = false;
    bool m_canceledByUser = false;
    bool m_viewOnly = false;
    std::function<LocalDisplay()> m_localDisplay;

    // The open login request
    bool m_canSavePassword = false;
    std::function<void(const Login &, bool)> m_onLogin;
    std::function<void()> m_onLoginRefused;

    QClipboard *m_clipboard;
    quint64 m_clipboardSourceId;
    // Some clipboard sources only provide their data after the application gains focus.
    bool m_clipboardRetryPending = false;
    KModifierKeyInfo *m_modifierKeyInfo;

    struct ModifierKey {
        int key = 0;
        quint32 nativeVirtualKey = 0;
        // Pressed by KRDC for a key typed elsewhere, see sendTypedKey()
        bool synthesized = false;
    };
    // By scan code: Qt::Key can't tell left from right, and both may be down
    QMap<quint32, ModifierKey> m_modifiers;
    struct PressedKey {
        int key = 0;
        quint32 nativeVirtualKey = 0;
    };
    // Keys other than modifiers that are down on the remote desktop, by scan code
    QHash<quint32, PressedKey> m_pressedKeys;

    QList<uint> m_typingQueue;
    int m_typingSkipped = 0;
    QTimer m_typingTimer;

#ifdef USE_SSH_TUNNEL
    SshTunnelThread *m_sshTunnelThread = nullptr;
    bool m_saveSshPassword = false;

    QString sshPasswordKey() const;
    void askForSshPassword();
    void confirmSshHostKey(const QString &host, int port, const QString &fingerprint);
    void requestSshPassword(SshTunnelThread::PasswordRequestFlags flags);
    void handleSshError(const QString &message, SshTunnelThread::Failure failure);
#endif
};

#endif
