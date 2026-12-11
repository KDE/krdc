/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2009-2010 Tony Murray <murraytony@gmail.com>
    SPDX-FileCopyrightText: 2021 Rafał Lalik <rafallalik@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include "connectionstatuswidget.h"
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
class FloatingToolBar;
class MinimizePixel;
class OverlayMessage;
class RemoteDesktopsModel;
class RemoteView;
class SystemTrayIcon;
class TabbedViewWidget;

class QContextMenuEvent;
class QDockWidget;
class QMenu;
class QScrollArea;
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

    QMap<QWidget *, RemoteView *> remoteViewList() const;
    QList<RemoteViewFactory *> remoteViewFactoriesList() const;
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
    void statusChanged(RemoteView::RemoteStatus status);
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
    void handleConnectionError(RemoteView *view, const ConnectionError &error);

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
    // Shows the remote desktop at a fixed @p zoom, turning off Fit to Window
    void setZoom(qreal zoom);
    void zoomStep(bool zoomIn);
    void setupActions();
    void loadAllPlugins();
    void showSettingsDialog(const QString &url, const QString &bookmarkAddress = QString(), const QString &bookmarkName = QString());
    QScrollArea *createScrollArea(QWidget *parent, RemoteView *remoteView);
    QUrl getInputUrl();
    void closeRemoteView(RemoteView *view);
    void detachRemoteView(RemoteView *view);
    void setAddressInput(const QUrl &url);
    ConnectionStatusWidget *statusWidgetFor(RemoteView *view) const;
    bool openConnection(const QUrl &newUrl,
                        bool switchFullscreenWhenConnected,
                        const QString &tabName,
                        RemoteViewFactory::ConnectionFile connectionFile,
                        bool promptForSettings = true,
                        QWidget *replacedTab = nullptr,
                        int autoReconnectAttempt = 0);
    /** @p autoReconnectAttempt counts automatic attempts; 0 when the user reconnects. */
    void reconnectInTab(QWidget *tab,
                        const QUrl &url,
                        const RemoteViewFactory::ConnectionFile &connectionFile,
                        bool promptForSettings = true,
                        int autoReconnectAttempt = 0);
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

    QMap<QWidget *, RemoteView *> m_remoteViewMap;
    QMap<int, RemoteViewFactory *> m_remoteViewFactories;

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
    KConfigGroup m_windowedAutoSaveGroup;
    MinimizePixel *m_minimizePixel = nullptr;

    OverlayMessage *m_overlayMessage = nullptr; // keyboard hints and short confirmations
    bool m_keyboardAnnouncedCaptured = false; // whether the last keyboard message said keys go to the remote desktop
    bool m_keyboardParked = false; // focus left the remote desktop because the window was deactivated
    QActionGroup *m_sendKeysActions = nullptr; // Send Keys and its entries
};

#include <QApplication>
#include <QMouseEvent>
#include <QScreen>

class MinimizePixel : public QWidget
{
    Q_OBJECT
public:
    explicit MinimizePixel(QWidget *parent)
        : QWidget(parent)
    {
        setFixedSize(1, 1);
        move(screen()->geometry().width() - 1, 0);
    }

Q_SIGNALS:
    void rightClicked();

protected:
    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::RightButton)
            Q_EMIT rightClicked();
    }
};

#include <QScrollArea>

class RemoteViewScrollArea : public QScrollArea
{
    Q_OBJECT
public:
    explicit RemoteViewScrollArea(QWidget *parent)
        : QScrollArea(parent)
    {
        viewport()->setBackgroundRole(QPalette::Base);
    }

    void setBackgroundColor(const QColor &color)
    {
        QPalette palette;
        palette.setColor(QPalette::Base, color);
        viewport()->setPalette(palette);
    }

    /** Connection progress and errors, shown over the remote view. */
    void setStatusWidget(ConnectionStatusWidget *statusWidget)
    {
        m_statusWidget = statusWidget;
        m_statusWidget->setGeometry(rect());
        m_statusWidget->raise();
    }

    ConnectionStatusWidget *statusWidget() const
    {
        return m_statusWidget;
    }

Q_SIGNALS:
    void resized(int w, int h);

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QScrollArea::resizeEvent(event);
        if (m_statusWidget) {
            m_statusWidget->setGeometry(rect());
        }
        Q_EMIT resized(width() - 2 * frameWidth(), height() - 2 * frameWidth());
    }

private:
    ConnectionStatusWidget *m_statusWidget = nullptr;
};

#endif
