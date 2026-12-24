/*
    SPDX-FileCopyrightText: 2002-2003 Tim Jansen <tim@tjansen.de>
    SPDX-FileCopyrightText: 2007-2008 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2021 Rafał Lalik <rafallalik@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef REMOTEVIEW_H
#define REMOTEVIEW_H

#include "krdccore_export.h"
#include "remoteconnection.h"

#include <QPointer>
#include <QWidget>

#include <memory>

#ifdef HAVE_WAYLAND
#include "shortcutinhibition_p.h"
#endif

class QAction;
class QDialog;

/**
 * Widget that displays a RemoteConnection: it paints the framebuffer, passes on input and asks the
 * user for what the connection needs.
 *
 * It sizes itself to the framebuffer, the zoom and scaling(). Subclass it if a protocol has to do
 * that in another way.
 */
class KRDCCORE_EXPORT RemoteView : public QWidget
{
    Q_OBJECT

public:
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
    };
    Q_ENUM(LocalCursorState)

    /** Takes ownership of @p connection. */
    explicit RemoteView(RemoteConnection *connection, QWidget *parent = nullptr);
    ~RemoteView() override;

    /** The connection this view displays, which lives as long as the view. */
    RemoteConnection *connection() const;

    /**
     * Checks whether the widget is in scale mode, where the remote desktop fits the window.
     * Always false if the connection does not support scaling.
     */
    virtual bool scaling() const;

    /**
     * Sets the state of the dot cursor, if supported by the backend.
     * @param state the new state (CursorOn or CursorOff)
     * @see localCursorState()
     */
    virtual void showLocalCursor(LocalCursorState state);

    /**
     * Returns the state of the local cursor.
     * @see showLocalCursor()
     */
    LocalCursorState localCursorState() const;

    /**
     * Returns the zoom used while @ref scaling() is false, where 1.0 shows the
     * remote desktop at its actual size.
     * @see setZoomFactor()
     */
    qreal zoomFactor() const;

    /**
     * Returns the displayed size relative to the actual size, also while fitting
     * the window.
     */
    virtual qreal currentZoom() const;

    /**
     * Whether every key, including shortcuts, goes to the remote desktop.
     * True while connected, not view-only and the view has keyboard focus.
     * @see keyboardCapturedChanged()
     */
    bool keyboardCaptured() const;

    /**
     * Sends a key typed on another widget, such as the session's tab, after
     * the view took focus.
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
     * Called when the configuration is changed. Also updates the connection.
     */
    virtual void updateConfiguration();

    /**
     * @return screenshot of the view
     */
    virtual QPixmap takeScreenshot();

public Q_SLOTS:
    /**
     * Called to enable or disable scaling.
     * Ignored if the connection does not support scaling.
     * @param scale true to enable, false to disable.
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
     * Called when the visible place changed so remote
     * view can resize itself.
     *
     * @param w width of the visible place
     * @param h height of the visible place
     */
    virtual void scaleResize(int w, int h);

Q_SIGNALS:
    /**
     * Emitted when the window should fit a new size of the remote desktop. Also
     * called when the size is known for the first time.
     * @param w the width of the view
     * @param h the height of the view
     */
    void framebufferSizeChanged(int w, int h);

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

    /**
     * Emitted when a backend needs the main window to enter or restore full
     * screen mode on a particular local screen.
     * @param screen the local screen that should contain the main window
     */
    void fullScreenRequested(QScreen *screen);

protected:
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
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

    virtual void handleMouseEvent(QMouseEvent *event);
    virtual void handleWheelEvent(QWheelEvent *event);
    virtual void handleDevicePixelRatioChange();

    /** Sizes the view for a new framebuffer size. */
    virtual void handleFramebufferResized();
    /** Repaints what shows @p region of the framebuffer. */
    virtual void handleFramebufferUpdated(const QRegion &region);
    /** Called when the remote desktop changes the shape of its cursor. */
    virtual void setRemoteCursor(const QCursor &cursor);

    /** The space for the view, see RemoteConnection::localDisplay(). */
    virtual QSize availableSize() const;
    /** The space for the view if no scroll bars were shown. */
    QSize sizeWithoutScrollBars() const;
    /** Whether to emit framebufferSizeChanged() when the remote desktop changes its size. The default is true. */
    virtual bool windowFollowsFramebuffer() const;

    QCursor localDefaultCursor() const;

    /**
     * Opens @p dialog without blocking, and deletes it once it is closed. It closes without a
     * result if the connection quits; otherwise @p onFinished gets its result.
     */
    void openPrompt(QDialog *dialog, const std::function<void(int result)> &onFinished);

    // Displayed size of a framebuffer pixel, in device independent pixels
    qreal m_horizontalFactor = 1.0;
    qreal m_verticalFactor = 1.0;
    bool m_scale = false;

private:
    void flushPendingHostKey();
    void setKeyboardGrabbed(bool grab);
    void handleStatusChanged(RemoteConnection::RemoteStatus status);
    void handleViewOnlyChanged(bool viewOnly);
    void askForLogin(const RemoteConnection::LoginRequest &request);
#ifdef USE_SSH_TUNNEL
    void confirmSshHostKey(const QString &host, int port, const QString &fingerprint);
#endif
    // The framebuffer pixel under position in the view, as a whole number
    QPointF framebufferPosition(const QPointF &position) const;
    // Sizes the view for the zoom while not scaling
    void applyZoom();

    RemoteConnection *const m_connection;
    QPointer<QDialog> m_prompt;
    qreal m_zoom = 1.0;
    LocalCursorState m_localCursorState = CursorOff;

    bool m_hasFocus = false;
    bool m_keyboardCaptured = false; // last state reported by keyboardCapturedChanged()
    bool m_keyboardIsGrabbed = false;
    QPointer<QAction> m_focusControlsAction;
    // Host key press, held back until we know if it is a tap or a modifier
    std::unique_ptr<QKeyEvent> m_pendingHostKey;

#ifdef HAVE_WAYLAND
    std::unique_ptr<ShortcutInhibition> m_inhibition;
#endif
};

#endif
