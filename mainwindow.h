/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2009-2010 Tony Murray <murraytony@gmail.com>
    SPDX-FileCopyrightText: 2021 Rafał Lalik <rafallalik@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include "connectionopener.h"
#include "protocolplugins.h"
#include "remoteview.h"

#include <KConfigGroup>
#include <KXmlGuiWindow>

#include <QPointer>

#include <memory>

class KPushButton;
class KToggleAction;
class KTabWidget;

class BookmarkManager;
class ConnectionTab;
class FloatingToolBar;
class HostSettingsEditor;
class NewConnectionPage;
class OverlayMessage;
class RemoteDesktopsModel;
class RemoteView;
class SessionActions;
class SystemTrayIcon;
class TabbedViewWidget;

class QDockWidget;
class QScreen;
class QToolBar;

class MainWindow : public KXmlGuiWindow
{
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    /** The views of all connections that are open or opening, in tab order. */
    QList<RemoteView *> remoteViewList() const;
    RemoteView *currentRemoteView() const;

public Q_SLOTS:
    void newConnection(const QUrl &newUrl = QUrl(), bool switchFullscreenWhenConnected = false, const QString &tabName = QString());

protected:
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void changeEvent(QEvent *event) override;
    void saveProperties(KConfigGroup &group) override;
    void applyMainWindowSettings(const KConfigGroup &group) override;
    void saveHostPrefs();

private Q_SLOTS:
    void restoreOpenSessions();
    void quit(bool systemEvent = false);
    void preferences();
    void configureNotifications();
    void showMenubar();
    void resizeTabWidget(int w, int h);
    void showRemoteViewToolbar();
    void switchFullscreen();
    void minimizeFullScreen();
    void disconnectHost();
    void closeTab(int index);
    void openTabSettings(int index);
    void tabContextMenu(int index, const QPoint &globalPos);
    void updateActionStatus();
    // Updates the Keyboard action and announces when keys start or stop going to the remote desktop
    void updateKeyboardState();
    void updateConfiguration();
    void tabChanged(int index);
    void newConnectionPage(bool clearInput = true);
    void openFromConnectionList(const QString &urlString, const QString &name);
    void createDockWidget();

private:
    void applyFullscreenState(bool fullscreen);
    /** On @p screen, or the current one if it is null. */
    void enterFullscreen(QScreen *screen);
    QToolBar *sessionToolbar() const;
    void focusNextArea(bool forward);
    void focusSessionControls();
    // Releases the keyboard by moving focus from the remote desktop to the Keyboard button
    void releaseSessionKeyboard();
    // Where focus waits for the user to come back to the session: its tab, or the page if tabs are hidden
    QWidget *sessionFocusAnchor() const;
    // What to say when keys go to the remote desktop, with how to get them back
    QString keyboardCapturedMessage() const;
    // What to say when keys go to this computer, with how to send them to the remote desktop
    QString keyboardLocalMessage() const;
    void focusCurrentPage(Qt::FocusReason reason);
    void updateNewConnectionTabCloseButton();
    void updateTabBarVisibility();
    void updateFullscreenAction(bool fullscreen);
    void updateCaptureAction();
    void setupActions();
    void updateProtocols();
    void showSettingsDialog(const QString &url, const QString &bookmarkAddress = QString());
    /** All connection tabs, including those whose connection ended, in tab order. */
    QList<ConnectionTab *> connectionTabs() const;
    /** Opens the window if it is hidden or minimized. */
    void showForConnecting();
    ConnectionTab *createConnectionTab(std::unique_ptr<RemoteView> view, const Connection &connection, bool fullscreen);
    void connectView(RemoteView *view);
    void connectTab(ConnectionTab *tab);
    /** Inserts @p tab before @p replacedTab, or last without one, and makes it current unless @p background is true. */
    void showConnectionTab(ConnectionTab *tab, const QString &name, ConnectionTab *replacedTab = nullptr, bool background = false);
    /** Opens the connection of @p tab again in a new tab in its place. */
    void reconnectInTab(ConnectionTab *tab, bool promptForSettings, int autoReconnectAttempt = 0);
    void editAddress(ConnectionTab *tab);
    void editSettingsAndReconnect(ConnectionTab *tab);
    void closeConnectionTab(ConnectionTab *tab);
    void showStatus(ConnectionTab *tab, RemoteConnection::RemoteStatus status);
    void handleConnected(ConnectionTab *tab);
    void handleConnectionError(ConnectionTab *tab);
    void handleConnectionEnded(const ConnectionTab *tab);
    /** The name shown in the tab of a connection, or empty when the tab shows its address. */
    QString connectionName(QWidget *tab, const QUrl &url) const;
    bool isHostConnected(const QString &urlString) const;
    void applyHostConfiguration(const QString &urlString);
    /** Applies the auto-reconnect setting to all error tabs. */
    void updateAutoReconnect();
    void setHostAutoReconnect(const QUrl &url, bool reconnect);

    QByteArray m_mainWindowGeometry;

    KToggleAction *m_menubarAction;
    TabbedViewWidget *m_tabWidget;
    NewConnectionPage *m_newConnectionPage = nullptr;

    FloatingToolBar *m_toolBar;

    SessionActions *m_sessionActions;
    BookmarkManager *m_bookmarkManager;

    ProtocolPlugins m_plugins;
    const ConnectionOpener m_connectionOpener{&m_plugins, this};
    HostSettingsEditor *m_hostSettingsEditor = nullptr;

    QPointer<ConnectionTab> m_fullscreenTab; // goes full screen when it connects

    SystemTrayIcon *m_systemTrayIcon;
    RemoteDesktopsModel *m_remoteDesktopsModel;
    QDockWidget *m_remoteDesktopsDockWidget;

    struct GuiItemsState {
        bool dockWidget;
        bool menuBar;
        bool statusBar;
        bool toolBar;
    };
    GuiItemsState m_guiItemsState{};
    bool m_fullscreenActive = false;
    bool m_updatingFullscreen = false;
    bool m_quitting = false;
    QStringList m_unopenedSessions; // remembered sessions that have no tab
    KConfigGroup m_windowedAutoSaveGroup;

    OverlayMessage *m_overlayMessage = nullptr; // keyboard hints and short confirmations
    bool m_keyboardAnnouncedCaptured = false; // whether the last keyboard message said keys go to the remote desktop
    bool m_keyboardParked = false; // focus left the remote desktop because the window was deactivated
};

#endif
