/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2009-2010 Tony Murray <murraytony@gmail.com>
    SPDX-FileCopyrightText: 2021 Rafał Lalik <rafallalik@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include "hostsettings.h"
#include "remoteview.h"
#include "remoteviewfactory.h"

#include <KConfigGroup>
#include <KXmlGuiWindow>

class KComboBox;
class KLineEdit;
class KPushButton;
class KToggleAction;
class KTabWidget;

class BookmarkManager;
class ConnectionStatusWidget;
class ConnectionTab;
class FloatingToolBar;
class OverlayMessage;
class RemoteDesktopsModel;
class RemoteView;
class SystemTrayIcon;
class TabbedViewWidget;
class ZoomSliderAction;

class QContextMenuEvent;
class QDockWidget;
class QMenu;
class QModelIndex;
class QActionGroup;
class QTableView;
class QToolBar;

class MainWindow : public KXmlGuiWindow
{
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    /** The views of all connections that are open or opening, in tab order. */
    QList<RemoteView *> remoteViewList() const;
    QList<RemoteViewFactory *> remoteViewFactoriesList() const;
    RemoteView *currentRemoteView() const;
    bool isHostConnected(const QString &urlString) const;
    void applyHostConfiguration(const QString &urlString);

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
    void takeScreenshot();
    void switchFullscreen();
    void minimizeFullScreen();
    void disconnectHost();
    void closeTab(int index);
    void openTabSettings(int index);
    void tabContextMenu(int index, const QPoint &globalPos);
    void viewOnly(bool viewOnly);
    void clipboardSharing(bool clipboardSharing);
    void showLocalCursor(bool showLocalCursor);
    void scale(bool scale);
    void updateActionStatus();
    // Updates the keyboard actions and announces when keys start or stop going to the remote desktop
    void updateKeyboardState();
    void updateConfiguration();
    void tabChanged(int index);
    QWidget *newConnectionWidget();
    void newConnectionPage(bool clearInput = true);
    void openFromRemoteDesktopsModel(const QModelIndex &index);
    void fillAddressFromConnection(const QModelIndex &index);
    void createDockWidget();
    void showConnectionColumnsMenu(const QPoint &pos);
    void saveConnectionListSort(const int logicalindex, const Qt::SortOrder order);

private:
    void applyFullscreenState(bool fullscreen);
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
    void showConnectionContextMenu(QTableView *table, const QContextMenuEvent &event);
    void addConnectionListOptions(QMenu &menu);
    void fillConnectionColumnsMenu(QMenu &menu);
    void updateNewConnectionTabCloseButton();
    void updateTabBarVisibility();
    void updateFullscreenAction(bool fullscreen);
    // Send Keys and capturing shortcuts
    void updateKeyboardActions();
    void typeClipboardText();
    void updateZoomStatus();
    // Shows the remote desktop at a fixed @p zoom, turning off Fit to Window. Saved to the host settings if @p save.
    void setZoom(qreal zoom, bool save = true);
    // Keeps the zoom fitting the width or height of the window, turning off Fit to Window
    void setFit(HostSettings::Fit fit);
    // Applies @p fit to @p tab and remembers it for the current window mode, without saving
    void storeFit(ConnectionTab *tab, HostSettings::Fit fit);
    void zoomStep(bool zoomIn);
    void setupActions();
    void loadAllPlugins();
    void updateProtocolInput();
    void showSettingsDialog(const QString &url, const QString &bookmarkAddress = QString(), const QString &bookmarkName = QString());
    QUrl getInputUrl();
    /** All connection tabs, including those whose connection ended, in tab order. */
    QList<ConnectionTab *> connectionTabs() const;
    void statusChanged(ConnectionTab *tab, RemoteView::RemoteStatus status);
    void handleConnectionError(ConnectionTab *tab, const ConnectionError &error);
    /** The view disconnected, whether or not the user asked for it. */
    void handleDisconnected(ConnectionTab *tab);
    /** Removes the view and leaves the tab open to show the error. */
    void detachRemoteView(ConnectionTab *tab);
    void closeRemoteView(ConnectionTab *tab);
    void setAddressInput(const QUrl &url);
    /** @p replacedTab is the tab to reconnect: the new tab takes its place and uses its connection file. */
    bool openConnection(const QUrl &newUrl,
                        bool switchFullscreenWhenConnected,
                        const QString &tabName,
                        ConnectionTab *replacedTab = nullptr,
                        bool promptForSettings = true,
                        int autoReconnectAttempt = 0);
    /** @p autoReconnectAttempt counts automatic attempts; 0 when the user reconnects. */
    void reconnectInTab(ConnectionTab *tab, bool promptForSettings = true, int autoReconnectAttempt = 0);
    /** The name shown in the tab of a connection, or empty when the tab shows its address. */
    QString connectionName(QWidget *tab, const QUrl &url) const;
    ConnectionError unexplainedDisconnect(const ConnectionStatusWidget *statusWidget) const;
    RemoteViewFactory *factoryFor(const QUrl &url) const;
    bool editHostSettings(const QUrl &url);
    KConfigGroup hostConfigGroup(const QUrl &url) const;
    /** Applies the auto-reconnect setting to all error tabs. */
    void updateAutoReconnect();
    void setHostAutoReconnect(const QUrl &url, bool reconnect);

    QByteArray m_mainWindowGeometry;

    KToggleAction *m_menubarAction;
    TabbedViewWidget *m_tabWidget;
    KComboBox *m_protocolInput;
    KLineEdit *m_addressInput;

    FloatingToolBar *m_toolBar;

    BookmarkManager *m_bookmarkManager;

    QMap<int, RemoteViewFactory *> m_remoteViewFactories;
    // Instantiated factories by plugin id, kept when disabled so open views stay valid
    QHash<QString, RemoteViewFactory *> m_loadedFactories;

    bool m_switchFullscreenWhenConnected;

    SystemTrayIcon *m_systemTrayIcon;
    QTableView *m_dockWidgetTableView;
    QTableView *m_newConnectionTableView;
    RemoteDesktopsModel *m_remoteDesktopsModel;
    QWidget *m_newConnectionWidget;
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
    QActionGroup *m_sendKeysActions = nullptr; // Send Keys and its entries
    ZoomSliderAction *m_zoomSlider = nullptr;
};

#endif
