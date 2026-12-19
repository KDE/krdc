/*
    SPDX-FileCopyrightText: 2002-2003 Tim Jansen <tim@tjansen.de>
    SPDX-FileCopyrightText: 2007-2008 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2021 Rafał Lalik <rafallalik@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef REMOTEVIEW_H
#define REMOTEVIEW_H

#include "connectionerror.h"
#include "krdccore_export.h"

#include <QClipboard>
#include <QHash>
#include <QMap>
#include <QPointer>
#include <QTimer>
#include <QUrl>
#include <QWidget>

#include <chrono>
#include <functional>
#include <memory>

#ifdef HAVE_WAYLAND
#include "shortcutinhibition_p.h"
#endif

#if defined(LIBSSH_FOUND)
#define USE_SSH_TUNNEL
#include "sshtunnelthread.h"
#endif

struct ModifierKey {
    int key;
    quint32 nativeVirtualKey;
    // Pressed by KRDC for a key typed elsewhere, see sendTypedKey()
    bool synthesized = false;
};

class HostPreferences;
class KModifierKeyInfo;
class KPasswordDialog;
class QAction;
class QKeyEvent;
class QScreen;
class QWindow;

/**
 * Generic widget that displays a remote framebuffer.
 * Implement this if you want to add another backend.
 *
 * Things to take care of:
 * @li The RemoteView is responsible for its size. In
 *     non-scaling mode, set the fixed size of the widget
 *     to the remote resolution. In scaling mode, set the
 *     maximum size to the remote size and minimum size to the
 *     smallest resolution that your scaler can handle.
 * @li if you override mouseMoveEvent()
 *     you must ignore the QEvent, because the KRDC widget will
 *     need it for stuff like toolbar auto-hide and bump
 *     scrolling. If you use x11Event(), make sure that
 *     MotionNotify events will be forwarded.
 *
 */
class KRDCCORE_EXPORT RemoteView : public QWidget
{
    Q_OBJECT

public:
    enum Quality {
        Unknown,
        High,
        Medium,
        Low,
    };
    Q_ENUM(Quality)

    /**
     * Describes the state of a local cursor, if there is such a concept in the backend.
     * With local cursors, there are two cursors: the cursor on the local machine (client),
     * and the cursor on the remote machine (server). Because there is usually some lag,
     * some backends show both cursors simultaneously. In the VNC backend the local cursor
     * is a dot and the remote cursor is the 'real' cursor, usually an arrow.
     */

    enum LocalCursorState {
        CursorOn, ///< Always show local cursor based on remote one (or fallback to default).
        CursorOff, ///< Never show local cursor, only the remote one.
        /// Try to measure the lag and enable the local cursor if the latency is too high.
        CursorAuto,
    };
    Q_ENUM(LocalCursorState)

    /**
     * State of the connection. The state of the connection is returned
     * by @ref RemoteView::status().
     *
     * Not every state transition is allowed. You are only allowed to transition
     * a state to the following state, with three exceptions:
     * @li You can move from every state directly to Disconnected
     * @li You can move from every state except Disconnected to
     *     Disconnecting
     * @li You can move from Disconnected to Connecting
     *
     * @ref RemoteView::setStatus() will follow this rules for you.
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

    enum ErrorCode {
        None = 0,
        Internal,
        Connection,
        Protocol,
        IO,
        Name,
        NoServer,
        ServerBlocked,
        Authentication,
    };
    Q_ENUM(ErrorCode)

    ~RemoteView() override;

    /**
     * Checks whether the backend supports scaling. The
     * default implementation returns false.
     * @return true if scaling is supported
     * @see scaling()
     */
    virtual bool supportsScaling() const;

    /**
     * Checks whether the widget is in scale mode. The
     * default implementation always returns false.
     * @return true if scaling is activated. Must always be
     *         false if @ref supportsScaling() returns false
     * @see supportsScaling()
     */
    virtual bool scaling() const;

    /**
     * Checks whether the backend supports the concept of local cursors. The
     * default implementation returns false.
     * @return true if local cursors are supported/known
     * @see LocalCursorState
     * @see showLocalCursor()
     * @see localCursorState()
     */
    virtual bool supportsLocalCursor() const;

    /**
     * Sets the state of the dot cursor, if supported by the backend.
     * The default implementation does nothing.
     * @param state the new state (CursorOn, CursorOff or
     *        CursorAuto)
     * @see localCursorState()
     * @see supportsLocalCursor()
     */
    virtual void showLocalCursor(LocalCursorState state);

    /**
     * Returns the state of the local cursor. The default implementation returns
     * always CursorOff.
     * @return true if local cursors are supported/known
     * @see showLocalCursor()
     * @see supportsLocalCursor()
     */
    virtual LocalCursorState localCursorState() const;

    /**
     * Checks whether the backend supports the view only mode. The
     * default implementation returns false.
     * @return true if view-only mode is supported
     * @see LocalCursorState
     * @see showLocalCursor()
     * @see localCursorState()
     */
    virtual bool supportsViewOnly() const;

    /**
     * Checks whether the view is in view-only mode. This means
     * that all input is ignored.
     */
    virtual bool viewOnly();

    /**
     * Checks whether the backend supports clipboard sharing. The
     * default implementation returns false.
     * @return true if clipboard sharing is supported
     * @see localClipboardChanged()
     * @see remoteClipboardChanged()
     * @see handleLocalClipboardChanged()
     */
    virtual bool supportsClipboardSharing() const;

    /**
     * Returns the zoom used while @ref scaling() is false, where 1.0 shows the
     * remote desktop at its actual size.
     * @see setZoomFactor()
     */
    qreal zoomFactor() const;

    /**
     * Returns the displayed size relative to the actual size, also while fitting
     * the window. The default implementation returns 1.0 while scaling.
     */
    virtual qreal currentZoom() const;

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
     * Whether every key, including shortcuts, goes to the remote desktop.
     * True while connected, not view-only and the view has keyboard focus.
     * @see keyboardCapturedChanged()
     */
    bool keyboardCaptured() const;

    /**
     * Sends a key typed on another widget, such as the session's tab, after
     * the view took focus. Presses Shift on the remote desktop if the key was
     * typed with it.
     */
    void sendTypedKey(QKeyEvent *event);

    /**
     * Display name of the host key, empty if it is disabled.
     */
    static QString hostKeyName();

    /**
     * Whether the key event is for the host key, false if it is disabled.
     */
    static bool isHostKey(const QKeyEvent *event);

    /** Sets the action whose shortcuts stay local while captured if the host key is disabled. */
    void setFocusControlsAction(QAction *action);

    /**
     * Returns the resolution of the remote framebuffer.
     * It should return a null @ref QSize when the size
     * is not known.
     * The backend must also emit a @ref framebufferSizeChanged()
     * when the size of the framebuffer becomes available
     * for the first time or the size changed.
     * @return the remote framebuffer size, a null QSize
     *         if unknown
     */
    virtual QSize framebufferSize();

    /**
     * Initiate the disconnection. This doesn't need to happen
     * immediately. The call must not block.
     * @see isQuitting()
     */
    void startQuitting();

    /**
     * Checks whether the view is currently quitting.
     * @return true if it is quitting
     * @see startQuitting()
     * @see setStatus()
     */
    virtual bool isQuitting();

    /**
     * @return the host the view is connected to
     */
    virtual QString host();

    /**
     * @return the port the view is connected to
     */
    virtual int port();

    /**
     * Initialize the view (for example by showing configuration
     * dialogs to the user) and start connecting. Should not block
     * without running the event loop (so displaying a dialog is ok).
     * When the view starts connecting the application must call
     * @ref setStatus() with the status Connecting.
     * @return true if successful (so far), false
     *         otherwise
     * @see connected()
     * @see disconnected()
     * @see disconnectedError()
     * @see statusChanged()
     */
    bool start();

    /**
     * Called when the configuration is changed.
     * The default implementation does nothing.
     */
    virtual void updateConfiguration();

    /**
     * @return screenshot of the view
     */
    virtual QPixmap takeScreenshot();

    /**
     * @return status of the caps lock key
     */
    bool isCapsLockEnabled();
    /**
     * @return status of the num lock key
     */
    bool isNumLockEnabled();
    /**
     * @return status of the scroll lock key
     */
    bool isScrollLockEnabled();

    /**
     * Returns the current host preferences of this view.
     */
    virtual HostPreferences *hostPreferences() = 0;

    /**
     * Returns the current status of the connection.
     * @return the status of the connection
     * @see setStatus()
     */
    RemoteStatus status();

    /** Whether the user canceled a backend prompt. @see setCanceledByUser() */
    bool canceledByUser() const;

    /**
     * @return the current url
     */
    QUrl url();

public Q_SLOTS:
    /**
     * Called to enable or disable scaling.
     * Ignored if @ref supportsScaling() is false.
     * The default implementation does nothing.
     * @param scale true to enable, false to disable.
     * @see supportsScaling()
     * @see scaling()
     */
    virtual void enableScaling(bool scale);

    /**
     * Sets the zoom used while @ref scaling() is false. It changes the displayed
     * size, never the remote resolution.
     * @param factor 1.0 for the actual size
     * @see zoomFactor()
     */
    void setZoomFactor(qreal factor);

    /**
     * Enables/disables the view-only mode.
     * Ignored if @ref supportsScaling() is false.
     * The default implementation does nothing.
     * @param viewOnly true to enable, false to disable.
     * @see supportsScaling()
     * @see viewOnly()
     */
    virtual void setViewOnly(bool viewOnly);

    /**
     * Called to let the backend know it when
     * we switch from/to fullscreen.
     * @param on true when switching to fullscreen,
     *           false when switching from fullscreen.
     */
    virtual void switchFullscreen(bool on);

    /**
     * Called when the full screen window is minimized or restored.
     * Backends using additional top-level windows can mirror the state there.
     */
    virtual void setFullscreenMinimized(bool minimized);

    /**
     * Sends a QKeyEvent to the remote server.
     * @param event the key to send
     */
    virtual void keyEvent(QKeyEvent *event);

    /**
     * Called when the visible place changed so remote
     * view can resize itself.
     *
     * @param w width of the remote view
     * @param h height of the remote view
     */
    virtual void scaleResize(int w, int h);

    /**
     * Internal handling of local clipboard change
     * Do not override in subclasses; implement handleLocalClipboardChanged() instead
     */
    void localClipboardChanged();

    /**
     * Internal handling of remote clipboard change
     * Subclasses must use this method to update local clipboard contents
     * Ownership of the data is transferred to the clipboard.
     */
    void remoteClipboardChanged(QMimeData *data);

Q_SIGNALS:
    /**
     * Emitted when the size of the remote screen changes. Also
     * called when the size is known for the first time.
     * @param w the width of the screen
     * @param h the height of the screen
     */
    void framebufferSizeChanged(int w, int h);

    /**
     * Emitted when the view connected successfully.
     */
    void connected();

    /**
     * Emitted when the view disconnected without error.
     */
    void disconnected();

    /**
     * Emitted when the view disconnected with error.
     */
    void disconnectedError();

    /**
     * Emitted when connecting failed or an established connection ended.
     * The view may still be alive; the application closes it.
     */
    void connectionError(const ConnectionError &error);

    /** Emitted when the backend starts and finishes restoring a dropped connection. */
    void reconnectingChanged(bool reconnecting, const QString &details);

    /**
     * Emitted when keys start or stop going to the remote desktop.
     * @see keyboardCaptured()
     */
    void keyboardCapturedChanged(bool captured);

    /**
     * Emitted when the user taps the host key while the keyboard is captured.
     * The receiver releases the keyboard by moving focus out of the view.
     */
    void keyboardReleaseRequested();

    void typingStarted();

    /**
     * Emitted when typeText() has typed everything queued, or stopped.
     * @param skipped the number of characters that could not be typed
     */
    void typingFinished(int skipped);

    /**
     * Emitted when the status of the view changed.
     * @param s the new status
     */
    void statusChanged(RemoteView::RemoteStatus s);

    /**
     * Emitted when a backend needs the main window to enter or restore full
     * screen mode on a particular local screen.
     * @param screen the local screen that should contain the main window
     */
    void fullScreenRequested(QScreen *screen);

    /**
     * Emitted when the password dialog is shown or hidden.
     * @param b true when the dialog is shown, false when it has been hidden
     */
    void showingPasswordDialog(bool b);

    /**
     * Emitted when the mouse on the remote side has been moved.
     * @param x the new x coordinate
     * @param y the new y coordinate
     * @param buttonMask the mask of mouse buttons (bit 0 for first mouse
     *                   button, 1 for second button etc)a
     */
    void mouseStateChanged(int x, int y, int buttonMask);

protected:
    RemoteView(QWidget *parent = nullptr);

    /** A key as Qt reports it on X11 and Wayland. */
    struct NativeKey {
        Qt::Key key;
        quint32 scanCode; // XKB keycode (evdev + 8)
        quint32 keysym; // X11 keysym
        Qt::KeyboardModifier modifier; // for modifier keys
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

    virtual bool startConnection() = 0;
    virtual void startQuittingConnection() = 0;

    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    bool event(QEvent *event) override;
    bool eventFilter(QObject *obj, QEvent *event) override;
    /**
     * Whether the view has keyboard focus.
     * Backends with extra windows should include those.
     */
    virtual bool hasInputFocus() const;
    /**
     * Updates whether the keyboard is captured, and the grab that sends
     * desktop shortcuts to the remote desktop while it is.
     */
    void updateKeyboardGrab();
    virtual void handleKeyEvent(QKeyEvent *event) = 0;
    virtual void handleWheelEvent(QWheelEvent *event) = 0;
    virtual void handleMouseEvent(QMouseEvent *event) = 0;
    virtual void handleLocalClipboardChanged(const QMimeData *data) = 0;
    virtual void handleDevicePixelRatioChange() { };
    /**
     * The status of the remote view.
     */
    RemoteStatus m_status;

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
    virtual void setStatus(RemoteStatus s);

    /** Emits connectionError(). */
    void reportError(const ConnectionError &error);

    /** Call before quitting because the user canceled a prompt, so no error is shown. */
    void setCanceledByUser();

    /** Best guess of the failing stage from the current status. */
    ConnectionError::Stage stageForCurrentStatus() const;

    QCursor localDefaultCursor() const;

    void unpressModifiers();
    // Releases keys other than modifiers that are still down on the remote desktop
    void unpressKeys();

    QString m_host;
    int m_port;
    bool m_canceledByUser = false;
    bool m_viewOnly;
    bool m_scale;
    QUrl m_url;
    qreal m_zoom;
    QClipboard *m_clipboard;
    quint64 m_clipboardSourceId;
    // By scan code: Qt::Key can't tell left from right, and both may be down
    QMap<quint32, ModifierKey> m_modifiers;
    KModifierKeyInfo *m_modifierKeyInfo;

#ifdef HAVE_WAYLAND
    std::unique_ptr<ShortcutInhibition> m_inhibition;
#endif

    bool passwordStorageEnabled() const;
    void initializePasswordDialog(KPasswordDialog &dialog);
    bool acceptPasswordDialog(const KPasswordDialog &dialog);

    QString readWalletPassword(bool fromUserNameOnly = false);
    void saveWalletPassword(const QString &password, bool fromUserNameOnly = false);
    void deleteWalletPassword(bool fromUserNameOnly = false);
    QString readWalletPasswordForKey(const QString &key);
    // Writes asynchronously. onSaved runs only on success while this view still exists.
    void saveWalletPasswordForKey(const QString &key, const QString &password, std::function<void()> onSaved = {});
    void deleteWalletPasswordForKey(const QString &key);

    LocalCursorState m_localCursorState;

private:
    // The keys sendKeyCombination() can press
    static const NativeKey *nativeKey(Qt::Key key);
    void forwardKeyEvent(QKeyEvent *event);
    void flushPendingHostKey();
    void setKeyboardGrabbed(bool grab);

    bool m_hasFocus = false;
    bool m_keyboardCaptured = false; // last state reported by keyboardCapturedChanged()
    bool m_keyboardIsGrabbed = false;
    QPointer<QAction> m_focusControlsAction;
    // Host key press, held back until we know if it is a tap or a modifier
    std::unique_ptr<QKeyEvent> m_pendingHostKey;
    struct PressedKey {
        int key;
        quint32 nativeVirtualKey;
    };
    // Keys other than modifiers that are down on the remote desktop, by scan code
    QHash<quint32, PressedKey> m_pressedKeys;

    void typeNextCharacter();
    QList<uint> m_typingQueue;
    int m_typingSkipped = 0;
    QTimer m_typingTimer;

#ifdef USE_SSH_TUNNEL
private:
    SshTunnelThread *m_sshTunnelThread;
    bool m_saveSshPassword = false;

    QString readWalletSshPassword();
    void saveWalletSshPassword();

private Q_SLOTS:
    void sshConfirmHostKey(const QString &host, int port, const QString &fingerprint);
    void sshRequestPassword(SshTunnelThread::PasswordRequestFlags flags);
    void sshErrorMessage(const QString &message, SshTunnelThread::Failure failure);
#endif
};

#endif
