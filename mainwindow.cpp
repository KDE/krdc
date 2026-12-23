/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2009-2010 Tony Murray <murraytony@gmail.com>
    SPDX-FileCopyrightText: 2021 Rafał Lalik <rafallalik@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "mainwindow.h"
#include "bookmarkmanager.h"
#include "bookmarkstore.h"
#include "config/preferencesdialog.h"
#include "connectionlistview.h"
#include "connectionstatuswidget.h"
#include "connectiontab.h"
#include "floatingtoolbar.h"
#include "hostsettings.h"
#include "hostsettingsdialog.h"
#include "hostsettingseditor.h"
#include "krdc_debug.h"
#include "newconnectionpage.h"
#include "overlaymessage.h"
#include "remotedesktopsmodel.h"
#include "sessionactions.h"
#include "settings.h"
#include "systemtrayicon.h"
#include "tabbedviewwidget.h"

#include <KActionCollection>
#include <KActionMenu>
#include <KComboBox>
#include <KLineEdit>
#include <KLocalizedString>
#include <KMessageBox>
#include <KNotifyConfigWidget>
#include <KToggleAction>
#include <KToggleFullScreenAction>
#include <KToolBar>
#include <KXMLGUIFactory>

#include <QAbstractItemView>
#include <QApplication>
#include <QContextMenuEvent>
#include <QDockWidget>
#include <QFontMetrics>
#include <QGroupBox>
#include <QGuiApplication>
#include <QIcon>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLayout>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QStatusBar>
#include <QStyle>
#include <QTabBar>
#include <QTabWidget>
#include <QTextDocument>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>
#include <QWindowStateChangeEvent>

#include <algorithm>
#include <array>
#include <functional>
#include <memory>
#include <utility>

namespace
{
QWidget *firstTabStop(QWidget *area)
{
    for (QWidget *widget = area->nextInFocusChain(); widget != area; widget = widget->nextInFocusChain()) {
        if (area->isAncestorOf(widget) && widget->isVisible() && widget->isEnabled() && (widget->focusPolicy() & Qt::TabFocus)) {
            return widget;
        }
    }
    return nullptr;
}

void enableToolbarKeyboardFocus(QToolBar *toolbar)
{
    // Qt toolbar buttons (including the overflow button) do not take Tab focus by default.
    const auto buttons = toolbar->findChildren<QToolButton *>(QString(), Qt::FindDirectChildrenOnly);
    for (QToolButton *button : buttons) {
        button->setFocusPolicy(Qt::FocusPolicy(button->focusPolicy() | Qt::TabFocus));
    }
}

// Toolbar tooltips with the shortcut and the host key needed for it during a session.
// Installed after KXmlGui's KToolTipHelper, so it runs first.
class ShortcutToolTips : public QObject
{
public:
    explicit ShortcutToolTips(QWidget *window)
        : QObject(window)
        , m_window(window)
    {
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() != QEvent::ToolTip) {
            return false;
        }
        auto *button = qobject_cast<QToolButton *>(watched);
        if (!button || button->window() != m_window || !button->defaultAction() || button->defaultAction()->shortcut().isEmpty()) {
            return false;
        }

        const QAction *action = button->defaultAction();
        const QString hostKey = RemoteView::hostKeyName();
        const QString toolTip = i18nc("@info:tooltip %1 is the tooltip of an action, %2 its shortcut",
                                      "%1 (%2)",
                                      action->toolTip(),
                                      action->shortcut().toString(QKeySequence::NativeText))
            + QLatin1Char('\n')
            + (hostKey.isEmpty()
                   ? i18nc("@info:tooltip", "While the remote desktop has focus, the shortcut goes to it.")
                   : i18nc("@info:tooltip %1 is the name of a key, such as Right Ctrl", "While the remote desktop has focus, tap %1 first.", hostKey));
        QToolTip::showText(static_cast<QHelpEvent *>(event)->globalPos(), toolTip, button);
        return true;
    }

private:
    QWidget *m_window;
};

// Notices taps of the host key in a window: a press and release with no other key or click in between.
// The view handles taps itself while it has focus; this lets them work everywhere else.
class HostKeyTaps : public QObject
{
public:
    HostKeyTaps(QWidget *window, std::function<void()> tapped)
        : QObject(window)
        , m_window(window)
        , m_tapped(std::move(tapped))
    {
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        switch (event->type()) {
        case QEvent::ShortcutOverride:
        case QEvent::KeyPress:
        case QEvent::KeyRelease: {
            // Only the first delivery, not the copies propagated to parents
            QWidget *receiver = QApplication::focusWidget() ? QApplication::focusWidget() : QApplication::activeWindow();
            if (watched != receiver || !receiver || receiver->window() != m_window) {
                break;
            }
            const auto *keyEvent = static_cast<QKeyEvent *>(event);
            if (!RemoteView::isHostKey(keyEvent)) {
                // A shortcut takes its key before the KeyPress, but not before the ShortcutOverride
                if (event->type() != QEvent::KeyRelease) {
                    m_pending = false;
                }
                break;
            }
            if (keyEvent->isAutoRepeat() || event->type() == QEvent::ShortcutOverride) {
                break;
            }
            if (event->type() == QEvent::KeyPress) {
                // With another modifier down it is a combination
                const Qt::KeyboardModifiers own = keyEvent->key() == Qt::Key_Control ? Qt::ControlModifier
                    : keyEvent->key() == Qt::Key_Alt                                 ? Qt::AltModifier
                    : keyEvent->key() == Qt::Key_Meta                                ? Qt::MetaModifier
                                                                                     : Qt::NoModifier;
                m_pending = (keyEvent->modifiers() & ~(own | Qt::KeypadModifier)) == Qt::NoModifier;
            } else if (std::exchange(m_pending, false)) {
                m_tapped();
            }
            break;
        }
        case QEvent::MouseButtonPress:
        case QEvent::Wheel:
            m_pending = false;
            break;
        default:
            break;
        }
        return false;
    }

private:
    QWidget *m_window;
    std::function<void()> m_tapped;
    bool m_pending = false;
};
}

MainWindow::MainWindow(QWidget *parent)
    : KXmlGuiWindow(parent)
    , m_toolBar(nullptr)
    , m_systemTrayIcon(nullptr)
    , m_remoteDesktopsDockWidget(nullptr)
{
    m_plugins.load();

    // Every key goes to the remote desktop while it has focus, so these settings are gone
    KConfigGroup generalGroup = Settings::self()->config()->group(QStringLiteral("General"));
    if (generalGroup.hasKey("GrabAllKeysOnFullscreen") || generalGroup.hasKey("SystemShortcuts")) {
        generalGroup.deleteEntry("GrabAllKeysOnFullscreen");
        generalGroup.deleteEntry("SystemShortcuts");
        generalGroup.sync();
    }

    setupActions();

    setStandardToolBarMenuEnabled(true);

    m_tabWidget = new TabbedViewWidget(this);
    m_tabWidget->setAutoFillBackground(true);
    m_tabWidget->setMovable(true);
    m_tabWidget->setTabPosition((QTabWidget::TabPosition)Settings::tabPosition());

    m_tabWidget->setTabsClosable(Settings::tabCloseButton());

    connect(m_tabWidget, &QTabWidget::tabCloseRequested, this, &MainWindow::closeTab);

    if (Settings::tabMiddleClick()) {
        connect(m_tabWidget, &TabbedViewWidget::mouseMiddleClick, this, &MainWindow::closeTab);
    }

    connect(m_tabWidget, &QTabWidget::tabBarDoubleClicked, this, &MainWindow::openTabSettings);

    m_tabWidget->tabBar()->setAccessibleName(i18nc("@label", "Connection tabs"));
    m_tabWidget->tabBar()->installEventFilter(this);
    connect(m_tabWidget->tabBar(), &QTabBar::tabMoved, this, &MainWindow::updateActionStatus);

    m_tabWidget->setMinimumSize(600, 400);
    setCentralWidget(m_tabWidget);

    m_overlayMessage = new OverlayMessage(m_tabWidget);
    connect(m_sessionActions, &SessionActions::messageRequested, m_overlayMessage, &OverlayMessage::showMessage);

    createDockWidget();

    setupGUI(ToolBar | Keys | Save | Create);
    for (QToolBar *toolbar : toolBars()) {
        enableToolbarKeyboardFocus(toolbar);
    }

    qApp->installEventFilter(new ShortcutToolTips(this));
    // Tapping the host key outside the remote desktop sends keys to it again
    qApp->installEventFilter(new HostKeyTaps(this, [this]() {
        RemoteView *view = currentRemoteView();
        if (view && !view->keyboardCaptured() && view->status() == RemoteView::Connected && !view->viewOnly() && !QApplication::activePopupWidget()) {
            view->setFocus(Qt::ShortcutFocusReason);
        }
    }));
    connect(qApp, &QApplication::focusChanged, this, &MainWindow::updateKeyboardState);

    connect(m_tabWidget, &QTabWidget::currentChanged, this, &MainWindow::tabChanged);

    if (Settings::showStatusBar()) {
        statusBar()->showMessage(i18n("KDE Remote Desktop Client started"));
    }

    updateActionStatus(); // disable remote view actions

    m_hostSettingsEditor = new HostSettingsEditor(&m_plugins, m_bookmarkManager->store(), this);
    connect(m_hostSettingsEditor, &HostSettingsEditor::settingsChanged, this, &MainWindow::applyHostConfiguration);
    connect(m_hostSettingsEditor, &HostSettingsEditor::settingsMoved, this, &MainWindow::updateAutoReconnect);

    m_newConnectionPage = new NewConnectionPage(m_remoteDesktopsModel, m_bookmarkManager->store(), this);
    updateProtocols();
    connect(m_newConnectionPage, &NewConnectionPage::addressEntered, this, [this]() {
        newConnection();
    });
    connect(m_newConnectionPage, &NewConnectionPage::connectRequested, this, &MainWindow::openFromConnectionList);
    connect(m_newConnectionPage, &NewConnectionPage::settingsRequested, this, [this](const QString &url) {
        showSettingsDialog(url);
    });
    m_tabWidget->addTab(m_newConnectionPage, i18n("New Connection"));
    updateNewConnectionTabCloseButton();

    if (Settings::rememberSessions()) {
        // Read now, so that quitting before the restore starts keeps them
        m_unopenedSessions = Settings::openSessions();
        m_unopenedSessions.removeAll(QString());
        // give some time to create and show the window first
        QTimer::singleShot(100, this, &MainWindow::restoreOpenSessions);
    }

    if (Settings::systemTrayIcon()) {
        m_systemTrayIcon = new SystemTrayIcon(this);
    }

    // Quitting from the system tray doesn't close a hidden window
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this]() {
        quit(true);
    });
}

MainWindow::~MainWindow()
{
    disconnect(qApp, &QApplication::focusChanged, this, &MainWindow::updateKeyboardState);
}

void MainWindow::setupActions()
{
    QAction *connectionAction = actionCollection()->addAction(QStringLiteral("new_connection"));
    connectionAction->setText(i18n("New Connection"));
    connectionAction->setIcon(QIcon::fromTheme(QStringLiteral("network-connect")));
    actionCollection()->setDefaultShortcuts(connectionAction, KStandardShortcut::openNew());
    connect(connectionAction, &QAction::triggered, this, [this]() {
        newConnectionPage();
    });

    QAction *addressAction = actionCollection()->addAction(QStringLiteral("focus_address"));
    addressAction->setText(i18nc("@action", "Go to Address"));
    actionCollection()->setDefaultShortcut(addressAction, Qt::CTRL | Qt::Key_L);
    connect(addressAction, &QAction::triggered, this, [this]() {
        newConnectionPage(false);
    });

    const auto addTabAction =
        [this](const QString &name, const QString &text, KStandardShortcut::StandardShortcut standard, QKeyCombination alternate, int offset) {
            QAction *action = actionCollection()->addAction(name);
            action->setText(text);
            auto shortcuts = KStandardShortcut::shortcut(standard);
            if (!shortcuts.contains(alternate)) {
                shortcuts.append(alternate);
            }
            actionCollection()->setDefaultShortcuts(action, shortcuts);
            connect(action, &QAction::triggered, this, [this, offset]() {
                const int count = m_tabWidget->count();
                if (count > 1) {
                    m_tabWidget->setCurrentIndex((m_tabWidget->currentIndex() + count + offset) % count);
                }
            });
        };
    addTabAction(QStringLiteral("next_tab"), i18nc("@action", "Next Tab"), KStandardShortcut::TabNext, Qt::CTRL | Qt::Key_Tab, 1);
    addTabAction(QStringLiteral("previous_tab"), i18nc("@action", "Previous Tab"), KStandardShortcut::TabPrev, Qt::CTRL | Qt::SHIFT | Qt::Key_Tab, -1);

    // Register the focus shortcuts on the window so they work without menu items.
    const auto addAreaAction = [this](const QString &name, const QString &text, QKeyCombination shortcut, bool forward) {
        QAction *action = actionCollection()->addAction(name);
        action->setText(text);
        actionCollection()->setDefaultShortcut(action, shortcut);
        connect(action, &QAction::triggered, this, [this, forward]() {
            focusNextArea(forward);
        });
        addAction(action);
    };
    addAreaAction(QStringLiteral("focus_next_area"), i18nc("@action", "Focus Next Area"), Qt::Key_F6, true);
    addAreaAction(QStringLiteral("focus_previous_area"), i18nc("@action", "Focus Previous Area"), Qt::SHIFT | Qt::Key_F6, false);

    QAction *focusControlsAction = actionCollection()->addAction(QStringLiteral("focus_session_controls"));
    focusControlsAction->setText(i18nc("@action", "Focus Session Controls"));
    focusControlsAction->setAutoRepeat(false);
    // RDP can put keyboard focus in a separate window on another monitor.
    focusControlsAction->setShortcutContext(Qt::ApplicationShortcut);
    actionCollection()->setDefaultShortcut(focusControlsAction, Qt::CTRL | Qt::ALT | Qt::Key_Home);
    connect(focusControlsAction, &QAction::triggered, this, &MainWindow::focusSessionControls);
    addAction(focusControlsAction);

    QAction *fullscreenAction = actionCollection()->addAction(
        QStringLiteral("switch_fullscreen")); // note: please do not switch to KStandardShortcut unless you know what you are doing (see history of this file)
    actionCollection()->setDefaultShortcuts(fullscreenAction, KStandardShortcut::fullScreen());
    connect(fullscreenAction, &QAction::triggered, this, &MainWindow::switchFullscreen);
    updateFullscreenAction(false);

    // Only enabled while the full screen toolbar exists. Not plugged into a
    // menu, so add it to the window directly for its shortcut to work.
    QAction *minimizeFullScreenAction = actionCollection()->addAction(QStringLiteral("minimize_fullscreen"));
    minimizeFullScreenAction->setIcon(QIcon::fromTheme(QStringLiteral("window-minimize")));
    minimizeFullScreenAction->setText(i18n("Minimize Full Screen Window"));
    minimizeFullScreenAction->setIconText(i18nc("@action:button Minimize the full screen window", "Minimize"));
    minimizeFullScreenAction->setEnabled(false);
    connect(minimizeFullScreenAction, &QAction::triggered, this, &MainWindow::minimizeFullScreen);
    addAction(minimizeFullScreenAction);

    m_sessionActions = new SessionActions(actionCollection(), this);
    connect(m_sessionActions, &SessionActions::hostSettingsChanged, this, &MainWindow::saveHostPrefs);
    connect(m_sessionActions, &SessionActions::clipboardSharingChanged, this, [this](const QUrl &url) {
        applyHostConfiguration(url.url());
    });
    connect(m_sessionActions, &SessionActions::viewOnlyChanged, this, &MainWindow::updateCaptureAction);

    QAction *disconnectAction = actionCollection()->addAction(QStringLiteral("disconnect"));
    disconnectAction->setText(i18n("Disconnect"));
    disconnectAction->setIcon(QIcon::fromTheme(QStringLiteral("network-disconnect")));
    actionCollection()->setDefaultShortcuts(disconnectAction, KStandardShortcut::close());
    connect(disconnectAction, &QAction::triggered, this, &MainWindow::disconnectHost);

    // Checked while keys go to the remote desktop, which is while it has focus. Its tooltip says where keys go.
    QAction *captureAction = actionCollection()->addAction(QStringLiteral("capture_shortcuts"));
    captureAction->setCheckable(true);
    captureAction->setIcon(QIcon::fromTheme(QStringLiteral("preferences-desktop-keyboard-shortcut")));
    captureAction->setText(i18n("Send Keyboard to Remote Desktop"));
    captureAction->setIconText(i18nc("@action:button", "Keyboard"));
    captureAction->setPriority(QAction::LowPriority); // icon only, like the session actions
    connect(captureAction, &QAction::triggered, this, [this](bool capture) {
        if (capture) {
            if (RemoteView *view = currentRemoteView()) {
                view->setFocus(Qt::OtherFocusReason);
            }
        } else {
            releaseSessionKeyboard();
        }
        updateCaptureAction();
    });

    QAction *hostSettingsAction = actionCollection()->addAction(QStringLiteral("host_settings"));
    hostSettingsAction->setText(i18n("Host Settings…"));
    hostSettingsAction->setIcon(QIcon::fromTheme(QStringLiteral("configure")));
    actionCollection()->setDefaultShortcut(hostSettingsAction, Qt::CTRL | Qt::SHIFT | Qt::Key_H);
    connect(hostSettingsAction, &QAction::triggered, this, [this]() {
        openTabSettings(m_tabWidget->currentIndex());
    });

    KStandardAction::quit(this, &MainWindow::quit, actionCollection());
    KStandardAction::preferences(this, &MainWindow::preferences, actionCollection());
    QAction *configNotifyAction = KStandardAction::configureNotifications(this, &MainWindow::configureNotifications, actionCollection());
    configNotifyAction->setVisible(false);
    m_menubarAction = KStandardAction::showMenubar(this, &MainWindow::showMenubar, actionCollection());
    m_menubarAction->setChecked(!menuBar()->isHidden());

    KActionMenu *bookmarkMenu = new KActionMenu(i18n("Bookmarks"), actionCollection());
    m_bookmarkManager = new BookmarkManager(actionCollection(), bookmarkMenu->menu(), this);
    actionCollection()->addAction(QStringLiteral("bookmark"), bookmarkMenu);
    connect(m_bookmarkManager, &BookmarkManager::openUrl, this, &MainWindow::newConnection);
    connect(m_bookmarkManager, &BookmarkManager::editBookmark, this, [this](const QString &address, const QUrl &url) {
        showSettingsDialog(url.toString(), address);
    });
}

void MainWindow::updateProtocols()
{
    m_newConnectionPage->setProtocols(m_plugins.schemes());
}

void MainWindow::restoreOpenSessions()
{
    // Entries stay until tried, so that quitting from a dialog meanwhile saves them
    qsizetype i = 0;
    while (i < m_unopenedSessions.size() && !m_quitting) {
        const QUrl url(m_unopenedSessions.at(i));
        if (m_plugins.find(url)) {
            newConnection(url);
            m_unopenedSessions.removeAt(i);
        } else {
            ++i; // Kept for when its plugin is enabled again
        }
    }
}

void MainWindow::newConnection(const QUrl &newUrl, bool switchFullscreenWhenConnected, const QString &tabName)
{
    openConnection(newUrl, switchFullscreenWhenConnected, tabName);
}

bool MainWindow::openConnection(const QUrl &newUrl,
                                bool switchFullscreenWhenConnected,
                                const QString &tabName,
                                ConnectionTab *replacedTab,
                                bool promptForSettings,
                                int autoReconnectAttempt)
{
    m_switchFullscreenWhenConnected = switchFullscreenWhenConnected;
    const QPointer<ConnectionTab> replacementTarget(replacedTab);
    RemoteViewFactory::ConnectionFile connectionFile = replacedTab ? replacedTab->connectionFile() : RemoteViewFactory::ConnectionFile();

    // Bring the main window to the front when a connection is initiated from
    // outside it (e.g. the system tray bookmark menu) so the user can see the
    // connection progress and interact with any credential dialogs.
    if (autoReconnectAttempt == 0 && (!isVisible() || isMinimized())) {
        setWindowState((windowState() & ~Qt::WindowMinimized) | Qt::WindowActive);
        show();
        raise();
        activateWindow();
    }

    QUrl url = newUrl.isEmpty() ? m_newConnectionPage->address() : newUrl;

    if (url.isLocalFile()) {
        connectionFile = m_plugins.loadConnectionFile(url);
        if (connectionFile.url.isValid()) {
            url = connectionFile.url;
        } else {
            KMessageBox::error(
                this,
                i18n("Unable to load connection data from “%1”.\nThe file may be damaged, or it is in a format KRDC does not support.", url.toLocalFile()),
                i18n("Load failed"));
            return false;
        }
    }

    if (!url.isValid() || (url.host().isEmpty() && url.port() < 0) || (!url.path().isEmpty() && url.path() != QStringLiteral("/"))) {
        KMessageBox::error(this,
                           i18n("“%1” is not a valid address.\n\nUse the form [username@]host[:port], for example: user@192.168.1.10:5900",
                                newUrl.isEmpty() ? m_newConnectionPage->addressText() : url.toDisplayString()),
                           i18n("Malformed URL"));
        m_newConnectionPage->selectAddress();
        return false;
    }

    if (autoReconnectAttempt == 0) {
        m_newConnectionPage->setAddress(url);
    }

    RemoteView *view = nullptr;
    KConfigGroup configGroup = HostSettingsEditor::configGroup(url);

    const bool fromFile = connectionFile.url.isValid();
    const bool newHostFromFile = fromFile && !configGroup.exists();

    RemoteViewFactory *factory = m_plugins.find(url);
    if (factory) {
        if (fromFile && !factory->importFileSettings(connectionFile.settings, configGroup, this, replacementTarget != nullptr)) {
            return false;
        }
        view = factory->createView(this, url, configGroup);
        qCDebug(KRDC) << "Found plugin to handle url (" << url.toDisplayString() << "): " << view->metaObject()->className();
    }

    if (!view) {
        const QStringList schemes = m_plugins.schemes();
        KMessageBox::error(this,
                           i18n("No installed plugin can handle the “%1” protocol.\nSupported protocols: %2", url.scheme(), schemes.join(QStringLiteral(", "))),
                           i18n("Unusable URL"));
        return false;
    }

    // Configure the view
    QString name = tabName;
    if (promptForSettings) {
        const std::unique_ptr<HostSettingsDialog> dialog(factory->createHostSettingsDialog(configGroup, this));
        if (dialog) {
            dialog->setConnectionName(tabName);
            if (!dialog->showDialogIfNeeded(this)) {
                if (newHostFromFile) {
                    configGroup.deleteGroup();
                }
                view->deleteLater();
                return false;
            }
            name = dialog->connectionName();
        }
    }

    if (replacedTab && m_tabWidget->indexOf(replacementTarget) < 0) {
        view->deleteLater();
        return false;
    }

    // The settings dialog may have named the connection; only its history entry follows, the
    // user's own bookmarks keep their names.
    if (name != tabName) {
        m_bookmarkManager->store()->renameInHistory(url, name);
    }

    const HostSettings *settings = view->hostSettings();
    view->showLocalCursor(settings->showLocalCursor() ? RemoteView::CursorOn : RemoteView::CursorOff);
    view->setViewOnly(settings->viewOnly());
    const bool fullscreen = isFullScreen() || switchFullscreenWhenConnected;

    view->setZoomFactor(SessionActions::savedZoom(settings));
    view->enableScaling(fullscreen ? settings->fullscreenScale() : settings->windowedScale());

    auto *tab = new ConnectionTab(view, url, connectionFile, m_tabWidget);
    tab->setFit(fullscreen ? settings->fullscreenFit() : settings->windowedFit());
    // Typing here goes to the session, see eventFilter()
    tab->installEventFilter(this);

    connect(view, &RemoteView::framebufferSizeChanged, this, &MainWindow::resizeTabWidget);
    connect(view, &RemoteView::statusChanged, tab, [this, tab](RemoteView::RemoteStatus status) {
        statusChanged(tab, status);
    });
    connect(view, &RemoteView::keyboardCapturedChanged, this, &MainWindow::updateKeyboardState);
    connect(view, &RemoteView::keyboardReleaseRequested, this, [this, view]() {
        if (view == currentRemoteView()) {
            releaseSessionKeyboard();
        }
    });
    connect(view, &RemoteView::disconnected, tab, [this, tab]() {
        handleDisconnected(tab);
    });
    connect(view, &RemoteView::connectionError, tab, [this, tab](const ConnectionError &error) {
        handleConnectionError(tab, error);
    });
    view->setFocusControlsAction(actionCollection()->action(QStringLiteral("focus_session_controls")));
    connect(view, &RemoteView::fullScreenRequested, this, [this, view](QScreen *screen) {
        if (view != currentRemoteView()) {
            return;
        }

        if (screen) {
            setScreen(screen);
            move(screen->geometry().topLeft());
        }

        if (isMinimized() || isFullScreen()) {
            showFullScreen();
        } else {
            switchFullscreen();
        }
    });

    ConnectionStatusWidget *statusWidget = tab->statusWidget();
    statusWidget->setReconnectAttempt(autoReconnectAttempt);
    connect(statusWidget, &ConnectionStatusWidget::cancelRequested, this, [this, tab]() {
        if (tab->view()) {
            closeRemoteView(tab);
        } else {
            // The view failed already, and the page is still checking why.
            closeTab(m_tabWidget->indexOf(tab));
        }
    });
    connect(statusWidget, &ConnectionStatusWidget::retryRequested, this, [this, tab]() {
        const bool promptForSettings = !tab->statusWidget()->sessionDisconnected();
        reconnectInTab(tab, promptForSettings);
    });
    connect(statusWidget, &ConnectionStatusWidget::editAddressRequested, this, [this, tab]() {
        const QUrl url = tab->url();
        closeTab(m_tabWidget->indexOf(tab));
        m_newConnectionPage->setAddress(url);
        newConnectionPage(false);
    });
    connect(statusWidget, &ConnectionStatusWidget::editSettingsRequested, this, [this, tab]() {
        // Not while the dialog is open; it may change the setting.
        tab->statusWidget()->stopReconnectCountdown();
        // The tab may be closed while the dialog is open.
        const QPointer<ConnectionTab> openTab(tab);
        if (!m_hostSettingsEditor->editForReconnect(tab->url(), this)) {
            updateAutoReconnect();
        } else if (openTab) {
            reconnectInTab(openTab, false);
        }
    });
    connect(statusWidget, &ConnectionStatusWidget::closeRequested, this, [this, tab]() {
        closeTab(m_tabWidget->indexOf(tab));
    });
    connect(statusWidget, &ConnectionStatusWidget::autoReconnectToggled, this, [this, tab](bool reconnect) {
        setHostAutoReconnect(tab->url(), reconnect);
    });
    connect(statusWidget, &ConnectionStatusWidget::autoReconnectRequested, this, [this, tab]() {
        reconnectInTab(tab, false, tab->statusWidget()->reconnectAttempt() + 1);
    });

    // An automatic attempt in a background tab must not take the user away from the current one.
    const bool background = autoReconnectAttempt > 0 && replacementTarget && replacementTarget != m_tabWidget->currentWidget();
    const int indexOfNewConnectionPage = m_tabWidget->indexOf(m_newConnectionPage);
    if (indexOfNewConnectionPage >= 0 && !background) {
        m_tabWidget->removeTab(indexOfNewConnectionPage);
    }

    const QString tabTitle = name.isEmpty() ? url.toDisplayString(QUrl::StripTrailingSlash) : name;
    const QIcon tabIcon = QIcon::fromTheme(QStringLiteral("krdc"));
    const int insertIndex = m_tabWidget->indexOf(replacementTarget);
    const int newIndex = insertIndex >= 0 ? m_tabWidget->insertTab(insertIndex, tab, tabIcon, tabTitle) : m_tabWidget->addTab(tab, tabIcon, tabTitle);
    m_tabWidget->setTabToolTip(newIndex, Qt::convertFromPlainText(tabTitle));
    if (!background) {
        m_tabWidget->setCurrentIndex(newIndex);
        focusCurrentPage(Qt::OtherFocusReason);
        // Lay out a tab bar that the new tab just showed, so that the view starts at its final size.
        QCoreApplication::sendPostedEvents(m_tabWidget, QEvent::LayoutRequest);
    }

    view->start();
    return true;
}

void MainWindow::openFromConnectionList(const QString &urlString, const QString &name)
{
    const QUrl url(urlString);
    // first check if url has already been opened; in case show the tab
    for (ConnectionTab *tab : connectionTabs()) {
        if (tab->view() && tab->view()->url() == url) {
            m_tabWidget->setCurrentWidget(tab);
            return;
        }
    }

    newConnection(url, false, name);
}

void MainWindow::resizeTabWidget(int w, int h)
{
    qCDebug(KRDC) << "tabwidget resize, view size: w: " << w << ", h: " << h;
    // A tab that reconnected in the background.
    if (auto *view = qobject_cast<RemoteView *>(sender()); view && view != currentRemoteView()) {
        return;
    }
    if (isFullScreen() || m_updatingFullscreen) {
        qCDebug(KRDC) << "in fullscreen mode or changing state, refusing to resize";
        return;
    }

    const QSize viewSize = QSize(w, h);
    QScreen *currentScreen = QGuiApplication::screenAt(geometry().center());
    if (!currentScreen) {
        return;
    }

    if (Settings::fullscreenOnConnect()) {
        const QSize screenSize = currentScreen->availableGeometry().size();

        if (screenSize == viewSize) {
            qCDebug(KRDC) << "screen size equal to target view size -> switch to fullscreen mode";
            switchFullscreen();
            return;
        }
    }

    if (Settings::resizeOnConnect()) {
        QWidget *currentWidget = m_tabWidget->currentWidget();
        const QSize newWindowSize = size() - currentWidget->frameSize() + viewSize;

        const QSize desktopSize = currentScreen->availableGeometry().size();
        qCDebug(KRDC) << "new window size: " << newWindowSize << " available space:" << desktopSize;

        if ((newWindowSize.width() >= desktopSize.width()) || (newWindowSize.height() >= desktopSize.height())) {
            qCDebug(KRDC) << "remote desktop needs more space than available -> show window maximized";
            setWindowState(windowState() | Qt::WindowMaximized);
            return;
        }
        setWindowState(windowState() & ~Qt::WindowMaximized);
        resize(newWindowSize);
    }
}

void MainWindow::statusChanged(ConnectionTab *tab, RemoteView::RemoteStatus status)
{
    qCDebug(KRDC) << status;

    // handleDisconnected() deals with the end of the connection
    RemoteView *view = tab->view();
    if (!view || status == RemoteView::Disconnecting || status == RemoteView::Disconnected) {
        return;
    }

    const QString host = view->url().host();
    ConnectionStatusWidget *statusWidget = tab->statusWidget();
    statusWidget->setStatus(status);
    if (status == RemoteView::Connected) {
        // Even after a non-fatal error: the session continued.
        if (view == currentRemoteView() && statusWidget->isAncestorOf(focusWidget())) {
            view->setFocus(Qt::OtherFocusReason);
        }
        statusWidget->hide();
    }

    QString iconName = QStringLiteral("krdc");
    QString message;

    switch (status) {
    case RemoteView::Connecting:
        iconName = QStringLiteral("network-connect");
        message = i18n("Connecting to %1", host);
        break;
    case RemoteView::Authenticating:
        iconName = QStringLiteral("dialog-password");
        message = i18n("Authenticating at %1", host);
        break;
    case RemoteView::Preparing:
        iconName = QStringLiteral("view-history");
        message = i18n("Preparing connection to %1", host);
        break;
    case RemoteView::Connected:
        iconName = QStringLiteral("krdc");
        message = i18n("Connected to %1", host);

        // when started with command line fullscreen argument
        if (m_switchFullscreenWhenConnected) {
            m_switchFullscreenWhenConnected = false;
            if (!isFullScreen()) {
                switchFullscreen();
            }
        }

        if (Settings::rememberHistory()) {
            m_bookmarkManager->store()->addToHistory(view->url(), connectionName(tab, view->url()));
        }

        break;
    default:
        break;
    }

    m_tabWidget->setTabIcon(m_tabWidget->indexOf(tab), QIcon::fromTheme(iconName));
    if (view == currentRemoteView()) {
        // The keyboard is only captured while connected
        updateKeyboardState();
    }
    if (Settings::showStatusBar()) {
        statusBar()->showMessage(message);
    }
}

void MainWindow::switchFullscreen()
{
    qCDebug(KRDC);

    // WindowStateChange applies the same transition for our action and the window manager.
    KToggleFullScreenAction::setFullScreen(this, !isFullScreen());
}

void MainWindow::applyMainWindowSettings(const KConfigGroup &group)
{
    // setAutoSaveSettings() also reloads the saved layout. During a fullscreen
    // transition only change the autosave policy; we restore the live UI state ourselves.
    if (!m_updatingFullscreen) {
        KXmlGuiWindow::applyMainWindowSettings(group);
        for (QToolBar *toolbar : toolBars()) {
            enableToolbarKeyboardFocus(toolbar);
        }
    }
}

void MainWindow::applyFullscreenState(bool fullscreen)
{
    if (m_fullscreenActive == fullscreen) {
        return;
    }
    m_fullscreenActive = fullscreen;
    QScopedValueRollback<bool> updatingFullscreen(m_updatingFullscreen, true);

    // Keys go to the remote desktop while it has focus, so only give it focus if it had it
    RemoteView *currentView = currentRemoteView();
    const bool keyboardLocal = currentView && currentView->status() == RemoteView::Connected && !currentView->viewOnly() && !currentView->keyboardCaptured();

    if (!fullscreen) {
        // Leaving full screen mode
        if (m_windowedAutoSaveGroup.isValid()) {
            setAutoSaveSettings(m_windowedAutoSaveGroup);
            m_windowedAutoSaveGroup = KConfigGroup();
        }

        m_remoteDesktopsDockWidget->setVisible(m_guiItemsState.dockWidget);
        menuBar()->setVisible(m_guiItemsState.menuBar);
        statusBar()->setVisible(m_guiItemsState.statusBar);
        toolBars().first()->setVisible(m_guiItemsState.toolBar);

        m_tabWidget->tabBar()->setHidden(m_tabWidget->count() <= 1 && !Settings::showTabBar());
        m_tabWidget->setDocumentMode(false);

        for (RemoteView *view : remoteViewList()) {
            view->switchFullscreen(false);
            view->enableScaling(view->hostSettings()->windowedScale());
        }

        if (m_toolBar) {
            m_toolBar->hideAndDestroy();
            m_toolBar->deleteLater();
            m_toolBar = nullptr;
        }
        actionCollection()->action(QStringLiteral("minimize_fullscreen"))->setEnabled(false);

        updateFullscreenAction(false);
    } else {
        // Entering full screen mode
        m_guiItemsState = {.dockWidget = !m_remoteDesktopsDockWidget->isHidden(),
                           .menuBar = !menuBar()->isHidden(),
                           .statusBar = !statusBar()->isHidden(),
                           .toolBar = !toolBars().first()->isHidden()};

        // Keep the group while autosaving is disabled: autoSaveConfigGroup()
        // returns an invalid group until autosaving is enabled again.
        m_windowedAutoSaveGroup = autoSaveConfigGroup();
        if (m_windowedAutoSaveGroup.isValid()) {
            setAutoSaveSettings(m_windowedAutoSaveGroup, false);
            resetAutoSaveSettings();
        }

        m_remoteDesktopsDockWidget->setVisible(false);
        menuBar()->setVisible(false);
        statusBar()->setVisible(false);
        toolBars().first()->setVisible(false);

        m_tabWidget->tabBar()->hide();
        m_tabWidget->setDocumentMode(true);

        for (RemoteView *currentView : remoteViewList()) {
            currentView->enableScaling(currentView->hostSettings()->fullscreenScale());
            currentView->switchFullscreen(true);
        }

        updateFullscreenAction(true);
        showRemoteViewToolbar();
    }

    for (ConnectionTab *tab : connectionTabs()) {
        RemoteView *view = tab->view();
        if (!view) {
            continue;
        }
        const HostSettings *settings = view->hostSettings();
        const HostSettings::Fit fit = fullscreen ? settings->fullscreenFit() : settings->windowedFit();
        // A side fit leaves its computed zoom behind, so go back to the saved one
        const bool restoreZoom = tab->fit() != HostSettings::Fit::None && fit == HostSettings::Fit::None;
        tab->setFit(fit);
        if (restoreZoom) {
            view->setZoomFactor(SessionActions::savedZoom(settings));
        }
    }

    if (keyboardLocal) {
        releaseSessionKeyboard();
    } else {
        focusCurrentPage(Qt::OtherFocusReason);
    }
    updateActionStatus();
}

void MainWindow::updateFullscreenAction(bool fullscreen)
{
    QAction *action = actionCollection()->action(QStringLiteral("switch_fullscreen"));
    if (fullscreen) {
        action->setIcon(QIcon::fromTheme(QStringLiteral("view-restore")));
        action->setText(i18n("Exit Full Screen Mode"));
        action->setIconText(i18nc("@action:button", "Exit Full Screen"));
    } else {
        action->setIcon(QIcon::fromTheme(QStringLiteral("view-fullscreen")));
        action->setText(i18n("Full Screen Mode"));
        action->setIconText(i18nc("@action:button", "Full Screen"));
    }
}

void MainWindow::focusCurrentPage(Qt::FocusReason reason)
{
    QWidget *page = m_tabWidget->currentWidget();
    if (m_newConnectionPage && page == m_newConnectionPage) {
        m_newConnectionPage->focusAddress(reason);
    } else if (auto *tab = qobject_cast<ConnectionTab *>(page)) {
        if (tab->statusWidget()->isVisible()) {
            tab->statusWidget()->setFocus(reason);
        } else if (RemoteView *view = tab->view()) {
            view->setFocus(reason);
        }
    }
}

QToolBar *MainWindow::sessionToolbar() const
{
    if (m_toolBar) {
        return m_toolBar;
    }
    return toolBars().value(0);
}

void MainWindow::focusNextArea(bool forward)
{
    QToolBar *toolbar = sessionToolbar();
    QWidget *page = m_tabWidget->currentWidget();
    std::array<QWidget *, 4> areas{toolbar, m_tabWidget->tabBar(), page, m_remoteDesktopsDockWidget};
    if (!forward) {
        std::reverse(areas.begin(), areas.end());
    }
    const auto current = std::find_if(areas.begin(), areas.end(), [focus = focusWidget()](QWidget *area) {
        return area && (area == focus || area->isAncestorOf(focus));
    });
    if (current != areas.end()) {
        std::rotate(areas.begin(), current + 1, areas.end());
    }
    const auto reason = forward ? Qt::TabFocusReason : Qt::BacktabFocusReason;
    for (QWidget *area : areas) {
        if (!area || !area->isVisible()) {
            continue;
        }
        if (area == page) {
            focusCurrentPage(reason);
            return;
        }
        QWidget *target = area == toolbar ? firstTabStop(toolbar) : area;
        if (target) {
            target->setFocus(reason);
            return;
        }
    }
}

void MainWindow::focusSessionControls()
{
    // An RDP session can also request this from a secondary full-screen window.
    if (!isActiveWindow()) {
        activateWindow();
    }
    if (QToolBar *toolbar = sessionToolbar(); toolbar && toolbar->isVisible()) {
        if (QWidget *button = firstTabStop(toolbar)) {
            button->setFocus(Qt::ShortcutFocusReason);
            return;
        }
    }
    if (auto *sessionMenu = qobject_cast<QMenu *>(guiFactory()->container(QStringLiteral("session"), this)); sessionMenu && currentRemoteView()) {
        sessionMenu->popup(mapToGlobal(QPoint(0, 0)));
        const auto entries = sessionMenu->actions();
        const auto first = std::find_if(entries.cbegin(), entries.cend(), [](const QAction *action) {
            return action->isVisible() && action->isEnabled() && !action->isSeparator();
        });
        if (first != entries.cend()) {
            sessionMenu->setActiveAction(*first);
        }
        return;
    }
    focusNextArea(true);
}

void MainWindow::releaseSessionKeyboard()
{
    // An RDP session can also request this from a secondary full-screen window.
    if (!isActiveWindow()) {
        activateWindow();
    }
    // The full-screen toolbar slides in when one of its buttons takes focus
    QAction *captureAction = actionCollection()->action(QStringLiteral("capture_shortcuts"));
    if (QToolBar *toolbar = sessionToolbar(); toolbar && toolbar->isVisible()) {
        if (QWidget *button = toolbar->widgetForAction(captureAction); button && button->isVisible()) {
            button->setFocus(Qt::ShortcutFocusReason);
            return;
        }
    }
    if (QWidget *anchor = sessionFocusAnchor()) {
        anchor->setFocus(Qt::ShortcutFocusReason);
    }
}

QWidget *MainWindow::sessionFocusAnchor() const
{
    QTabBar *tabBar = m_tabWidget->tabBar();
    return tabBar->isVisible() ? tabBar : m_tabWidget->currentWidget();
}

QString MainWindow::keyboardLocalMessage() const
{
    const QString hostKey = RemoteView::hostKeyName();
    return hostKey.isEmpty() ? i18nc("@info", "Keys go to this computer. Click the remote desktop to send keys to it.")
                             : i18nc("@info %1 is the name of a key, such as Right Ctrl",
                                     "Keys go to this computer. Tap %1 or click the remote desktop to send keys to it.",
                                     hostKey);
}

QString MainWindow::keyboardCapturedMessage() const
{
    const QString hostKey = RemoteView::hostKeyName();
    if (!hostKey.isEmpty()) {
        return i18nc("@info %1 is the name of a key, such as Right Ctrl", "Keys go to the remote desktop. Tap %1 to use them on this computer.", hostKey);
    }
    const auto shortcuts = actionCollection()->action(QStringLiteral("focus_session_controls"))->shortcuts();
    const auto shortcut = std::find_if(shortcuts.cbegin(), shortcuts.cend(), [](const QKeySequence &shortcut) {
        return !shortcut.isEmpty();
    });
    if (shortcut != shortcuts.cend()) {
        return i18nc("@info %1 is a shortcut",
                     "Keys go to the remote desktop. Press %1 to use them on this computer.",
                     shortcut->toString(QKeySequence::NativeText));
    }
    return i18nc("@info", "Keys go to the remote desktop. Click outside it to use them on this computer.");
}

void MainWindow::minimizeFullScreen()
{
    for (RemoteView *view : remoteViewList()) {
        view->setFullscreenMinimized(true);
    }
    showMinimized();
}

void MainWindow::disconnectHost()
{
    qCDebug(KRDC);

    auto *tab = qobject_cast<ConnectionTab *>(m_tabWidget->currentWidget());
    if (tab && tab->view()) {
        closeRemoteView(tab);
    } else {
        // An error tab, whose session is already gone, or the new connection page
        closeTab(m_tabWidget->currentIndex());
    }
}

void MainWindow::handleDisconnected(ConnectionTab *tab)
{
    qCDebug(KRDC);

    if (!tab->view()) {
        return;
    }

    // Keep the tab to show the error.
    if (tab->statusWidget()->hasFatalError()) {
        detachRemoteView(tab);
        return;
    }

    // Explain an unrequested disconnect instead of closing the tab. The backend's
    // reason may arrive just after, so wait one pass.
    QTimer::singleShot(0, tab, [this, tab]() {
        RemoteView *view = tab->view();
        ConnectionStatusWidget *statusWidget = tab->statusWidget();
        if (!view || statusWidget->hasFatalError()) {
            return;
        }
        if (view->canceledByUser()) {
            closeRemoteView(tab);
            return;
        }
        // A non-fatal error shown during setup explains it, unless the session connected since.
        if (statusWidget->hasError() && !statusWidget->wasConnected()) {
            statusWidget->show();
            detachRemoteView(tab);
            return;
        }
        handleConnectionError(tab, unexplainedDisconnect(statusWidget));
    });
}

void MainWindow::detachRemoteView(ConnectionTab *tab)
{
    RemoteView *view = tab->releaseView();
    if (!view) {
        return;
    }

    saveHostPrefs();
    if (!view->isQuitting()) {
        view->startQuitting();
    }
    // Before full screen teardown, which can resize the tab.
    tab->takeWidget();
    view->deleteLater();

    if (isFullScreen() && m_tabWidget->currentWidget() == tab) {
        switchFullscreen();
    }
    updateActionStatus();
    updateKeyboardState();
}

void MainWindow::closeRemoteView(ConnectionTab *tab)
{
    saveHostPrefs();
    closeTab(m_tabWidget->indexOf(tab));
}

void MainWindow::closeTab(int index)
{
    QWidget *widget = m_tabWidget->widget(index);
    if (!widget) {
        return;
    }
    QWidget *focus = focusWidget();
    const bool focusWasInTab = widget == focus || widget->isAncestorOf(focus);
    const bool isNewConnectionPage = widget == m_newConnectionPage;

    if (isNewConnectionPage && m_tabWidget->count() == 1) {
        return;
    }

    if (!isNewConnectionPage) {
        auto *tab = qobject_cast<ConnectionTab *>(widget);
        if (!tab) {
            return;
        }
        // An error tab has no view
        if (RemoteView *view = tab->releaseView()) {
            view->startQuitting();
        }
        tab->deleteLater();
    }

    m_tabWidget->removePage(widget);

    // if closing the last connection, create new connection tab
    if (m_tabWidget->count() == 0) {
        newConnectionPage(false);
    }

    // if the newConnectionWidget is the only tab and we are fullscreen, switch to window mode
    if (isFullScreen() && m_tabWidget->count() == 1 && m_tabWidget->currentWidget() == m_newConnectionPage) {
        switchFullscreen();
    }

    updateNewConnectionTabCloseButton();
    updateActionStatus();
    if (focusWasInTab) {
        focusCurrentPage(Qt::OtherFocusReason);
    }
}

void MainWindow::updateNewConnectionTabCloseButton()
{
    const int index = m_tabWidget->indexOf(m_newConnectionPage);
    if (index < 0) {
        return;
    }

    QTabBar *tabBar = m_tabWidget->tabBar();
    const auto side = static_cast<QTabBar::ButtonPosition>(tabBar->style()->styleHint(QStyle::SH_TabBar_CloseButtonPosition, nullptr, tabBar));
    if (QWidget *closeButton = tabBar->tabButton(index, side)) {
        // The page is reopened whenever the last tab closes
        closeButton->setVisible(m_tabWidget->count() > 1);
    }
}

void MainWindow::openTabSettings(int index)
{
    if (index == -1) {
        newConnectionPage();
        return;
    }
    auto *tab = qobject_cast<ConnectionTab *>(m_tabWidget->widget(index));
    if (!tab) {
        return;
    }
    // Not view(), which is already null if reconnecting was canceled
    RemoteView *view = qobject_cast<RemoteView *>(tab->widget());
    if (!view) {
        return;
    }

    const QString url = view->url().url();
    qCDebug(KRDC) << url;

    showSettingsDialog(url);
}

void MainWindow::showSettingsDialog(const QString &url, const QString &bookmarkAddress)
{
    m_hostSettingsEditor->editConnection(url, isHostConnected(url), this, bookmarkAddress);
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::ContextMenu) {
        const auto *contextEvent = static_cast<QContextMenuEvent *>(event);
        const bool keyboard = contextEvent->reason() == QContextMenuEvent::Keyboard;
        QTabBar *tabBar = m_tabWidget->tabBar();
        if (watched == tabBar) {
            const int index = keyboard ? tabBar->currentIndex() : tabBar->tabAt(contextEvent->pos());
            tabContextMenu(index, keyboard ? tabBar->mapToGlobal(tabBar->tabRect(index).center()) : contextEvent->globalPos());
            return true;
        }
    }
    // Typing on a session's tab, or its page while tabs are hidden, sends the keys to it.
    // Enter only moves focus into it. Other keys keep working as usual.
    if (event->type() == QEvent::KeyPress && (watched == m_tabWidget->tabBar() || watched == m_tabWidget->currentWidget())
        && static_cast<QWidget *>(watched)->hasFocus()) {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        RemoteView *view = currentRemoteView();
        if (view && view->status() == RemoteView::Connected && !view->viewOnly()) {
            const auto modifiers = keyEvent->modifiers() & ~(Qt::KeypadModifier | Qt::GroupSwitchModifier);
            const bool enter = (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) && modifiers == Qt::NoModifier;
            const QString text = keyEvent->text();
            const bool typing = (modifiers & ~Qt::ShiftModifier) == Qt::NoModifier && !text.isEmpty() && text.at(0).isPrint();
            if (enter || typing) {
                view->setFocus(Qt::OtherFocusReason);
                if (typing) {
                    view->sendTypedKey(keyEvent);
                }
                return true;
            }
        }
    }
    if (event->type() == QEvent::KeyPress && watched == m_tabWidget->tabBar()
        && (m_tabWidget->tabPosition() == QTabWidget::West || m_tabWidget->tabPosition() == QTabWidget::East)) {
        const auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->modifiers() == Qt::NoModifier && (keyEvent->key() == Qt::Key_Up || keyEvent->key() == Qt::Key_Down)) {
            const int next = m_tabWidget->currentIndex() + (keyEvent->key() == Qt::Key_Up ? -1 : 1);
            if (next >= 0 && next < m_tabWidget->count()) {
                m_tabWidget->setCurrentIndex(next);
            }
            return true;
        }
    }
    return KXmlGuiWindow::eventFilter(watched, event);
}

void MainWindow::tabContextMenu(int index, const QPoint &globalPos)
{
    const QPointer<QWidget> tab = m_tabWidget->widget(index);
    if (!tab) {
        return;
    }

    QMenu menu(this);
    if (auto *connectionTab = qobject_cast<ConnectionTab *>(tab); connectionTab && connectionTab->view()) {
        const QUrl url = connectionTab->view()->url();
        menu.addAction(QIcon::fromTheme(QStringLiteral("bookmark-new")), i18nc("@action:inmenu", "Add &Bookmark"), this, [this, url]() {
            m_bookmarkManager->store()->add(url, url.toDisplayString(QUrl::StripTrailingSlash));
        });
        menu.addAction(QIcon::fromTheme(QStringLiteral("configure")), i18nc("@action:inmenu", "&Host Settings…"), this, [this, tab]() {
            if (tab) {
                openTabSettings(m_tabWidget->indexOf(tab));
            }
        });
        menu.addSeparator();
    }
    const auto addMoveAction = [this, &menu, tab, index](const QString &text, int offset) {
        QAction *action = menu.addAction(text, this, [this, tab, offset]() {
            const int from = m_tabWidget->indexOf(tab);
            const int to = from + offset;
            if (from >= 0 && to >= 0 && to < m_tabWidget->count()) {
                m_tabWidget->moveTab(from, to);
            }
        });
        action->setEnabled(index + offset >= 0 && index + offset < m_tabWidget->count());
    };
    addMoveAction(i18nc("@action:inmenu", "Move Tab &Backward"), -1);
    addMoveAction(i18nc("@action:inmenu", "Move Tab &Forward"), 1);
    menu.addSeparator();
    QAction *closeAction = menu.addAction(QIcon::fromTheme(QStringLiteral("tab-close")), i18nc("@action:inmenu", "&Close Tab"), this, [this, tab]() {
        closeTab(m_tabWidget->indexOf(tab));
    });
    closeAction->setEnabled(tab != m_newConnectionPage || m_tabWidget->count() > 1);
    menu.exec(globalPos);
}

void MainWindow::updateKeyboardState()
{
    updateCaptureAction();

    // Announce what the user did, not menus or other windows taking focus for a while
    RemoteView *view = currentRemoteView();
    const bool captured = view && view->keyboardCaptured();
    if (!isActiveWindow() || QApplication::activePopupWidget() || captured == m_keyboardAnnouncedCaptured) {
        return;
    }
    m_keyboardAnnouncedCaptured = captured;
    const bool parked = std::exchange(m_keyboardParked, false);

    if (captured) {
        m_overlayMessage->showMessage(keyboardCapturedMessage(), 4000);
    } else if (view && view->status() == RemoteView::Connected && !view->viewOnly()) {
        const QString hostKey = RemoteView::hostKeyName();
        QString message;
        if (parked) {
            message = hostKey.isEmpty()
                ? i18nc("@info", "Type or click to send keys to the remote desktop.")
                : i18nc("@info %1 is the name of a key, such as Right Ctrl", "Tap %1, type or click to send keys to the remote desktop.", hostKey);
        } else {
            message = keyboardLocalMessage();
        }
        m_overlayMessage->showMessage(message, 4000);
    } else {
        m_overlayMessage->hide();
    }
}

void MainWindow::showRemoteViewToolbar()
{
    qCDebug(KRDC);

    if (!m_toolBar) {
        m_toolBar = new FloatingToolBar(this, this);
        m_toolBar->setAccessibleName(i18nc("@label", "Full screen session controls"));
        m_toolBar->setSide(FloatingToolBar::Top);

        // Controls the toolbar itself, so away from the session actions
        QAction *pinToolBarAction = new QAction(m_toolBar);
        pinToolBarAction->setCheckable(true);
        pinToolBarAction->setIcon(QIcon::fromTheme(QStringLiteral("window-pin")));
        pinToolBarAction->setText(i18n("Keep Toolbar Visible"));
        connect(pinToolBarAction, &QAction::triggered, m_toolBar, &FloatingToolBar::setSticky);
        m_toolBar->addAction(pinToolBarAction);
        m_toolBar->addSeparator();

        KComboBox *sessionComboBox = new KComboBox(m_toolBar);
        sessionComboBox->setAccessibleName(i18nc("@label:listbox", "Connection tabs"));
        sessionComboBox->setStyleSheet(QStringLiteral("QComboBox:!editable{background:transparent;}"));
        sessionComboBox->setModel(m_tabWidget->getModel());
        sessionComboBox->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        sessionComboBox->setCurrentIndex(m_tabWidget->currentIndex());
        connect(sessionComboBox, &QComboBox::activated, m_tabWidget, &QTabWidget::setCurrentIndex);
        connect(m_tabWidget, &QTabWidget::currentChanged, sessionComboBox, &QComboBox::setCurrentIndex);
        m_toolBar->addWidget(sessionComboBox);

        m_toolBar->addAction(actionCollection()->action(QStringLiteral("new_connection")));
        m_toolBar->addSeparator();

        // The same groups, in the same order, as the main toolbar
        const auto addActions = [this](const QStringList &names) {
            for (const QString &name : names) {
                m_toolBar->addAction(actionCollection()->action(name));
            }
        };
        addActions({QStringLiteral("zoom")});
        m_toolBar->addSeparator();
        addActions({QStringLiteral("capture_shortcuts"), QStringLiteral("send_keys")});
        m_toolBar->addSeparator();
        addActions({QStringLiteral("clipboard_sharing"), QStringLiteral("take_screenshot")});

        // The menu bar is hidden, so the Session menu has the actions that are not on the toolbar
        KActionMenu *sessionMenu =
            new KActionMenu(QIcon::fromTheme(QStringLiteral("application-menu")), i18nc("@action:button Opens the Session menu", "Session"), m_toolBar);
        sessionMenu->setPopupMode(QToolButton::InstantPopup);
        connect(sessionMenu->menu(), &QMenu::aboutToShow, this, [this, sessionMenu]() {
            // Filled when opened, as configuring the toolbars rebuilds the menu bar
            sessionMenu->menu()->clear();
            if (auto *menu = qobject_cast<QMenu *>(factory()->container(QStringLiteral("session"), this))) {
                sessionMenu->menu()->addActions(menu->actions());
            }
        });
        m_toolBar->addAction(sessionMenu);
        m_toolBar->addSeparator();

        // In title bar order: minimize, restore, then Disconnect for close
        actionCollection()->action(QStringLiteral("minimize_fullscreen"))->setEnabled(true);
        addActions({QStringLiteral("minimize_fullscreen"), QStringLiteral("switch_fullscreen")});
        m_toolBar->addSeparator();

        m_toolBar->addAction(actionCollection()->action(QStringLiteral("disconnect")));
        enableToolbarKeyboardFocus(m_toolBar);

        // When docked left/right, shrink the session combobox to one toolbar button wide so
        // the bar stays a slim column.
        connect(m_toolBar, &QToolBar::orientationChanged, sessionComboBox, [this, sessionComboBox](Qt::Orientation orientation) {
            const bool vertical = orientation == Qt::Vertical;
            const QWidget *button = m_toolBar->widgetForAction(actionCollection()->action(QStringLiteral("switch_fullscreen")));
            sessionComboBox->setSizeAdjustPolicy(vertical ? QComboBox::AdjustToMinimumContentsLengthWithIcon : QComboBox::AdjustToContents);
            sessionComboBox->setMaximumWidth(vertical && button ? button->sizeHint().width() : QWIDGETSIZE_MAX);
            // the dropdown list is only as wide as the combobox by default; keep the names readable
            QAbstractItemView *list = sessionComboBox->view();
            list->setMinimumWidth(vertical ? list->sizeHintForColumn(0) + 2 * list->frameWidth() : 0);
        });
    }
    // A window-manager transition may have resized the window before this
    // toolbar existed, so do not rely on its resize event filter to show it.
    m_toolBar->showAndAnimate();
}

void MainWindow::updateActionStatus()
{
    qCDebug(KRDC) << m_tabWidget->currentIndex();

    const bool onNewConnectionPage = m_newConnectionPage && m_tabWidget->currentWidget() == m_newConnectionPage;
    const RemoteView *view = currentRemoteView();

    actionCollection()->action(QStringLiteral("new_connection"))->setEnabled(!onNewConnectionPage);
    const bool multipleTabs = m_tabWidget->count() > 1;
    actionCollection()->action(QStringLiteral("next_tab"))->setEnabled(multipleTabs);
    actionCollection()->action(QStringLiteral("previous_tab"))->setEnabled(multipleTabs);

    actionCollection()->action(QStringLiteral("host_settings"))->setEnabled(view);
    // Error tabs and the new connection page have no session, so the action only closes them
    QAction *disconnectAction = actionCollection()->action(QStringLiteral("disconnect"));
    if (view) {
        disconnectAction->setText(i18n("Disconnect"));
        disconnectAction->setIcon(QIcon::fromTheme(QStringLiteral("network-disconnect")));
    } else {
        disconnectAction->setText(i18n("Close Tab"));
        disconnectAction->setIcon(QIcon::fromTheme(QStringLiteral("tab-close")));
    }
    // The new connection page is reopened whenever the last tab closes
    disconnectAction->setEnabled(onNewConnectionPage ? m_tabWidget->count() > 1 : m_tabWidget->count() > 0);

    m_sessionActions->setTab(qobject_cast<ConnectionTab *>(m_tabWidget->currentWidget()));
    updateCaptureAction();
}

void MainWindow::updateCaptureAction()
{
    const RemoteView *view = currentRemoteView();
    QAction *captureAction = actionCollection()->action(QStringLiteral("capture_shortcuts"));
    const bool captured = view && view->keyboardCaptured();
    const bool canCapture = view && !view->viewOnly() && view->status() == RemoteView::Connected;
    captureAction->setEnabled(canCapture);
    captureAction->setChecked(captured);
    if (captured) {
        captureAction->setToolTip(keyboardCapturedMessage());
    } else if (canCapture) {
        captureAction->setToolTip(keyboardLocalMessage());
    } else {
        captureAction->setToolTip(i18nc("@info:tooltip", "Sends every key, including shortcuts such as Alt+Tab, to the remote desktop while it has focus"));
    }
}

void MainWindow::preferences()
{
    // An instance of your dialog could be already created and could be
    // cached, in which case you want to display the cached dialog
    // instead of creating another one
    if (PreferencesDialog::showDialog(QStringLiteral("preferences"))) {
        return;
    }

    // KConfigDialog didn't find an instance of this dialog, so lets
    // create it:
    PreferencesDialog *dialog = new PreferencesDialog(this, Settings::self());

    // User edited the configuration - update your local copies of the
    // configuration data
    connect(dialog, &KConfigDialog::settingsChanged, this, &MainWindow::updateConfiguration);
    connect(dialog, &PreferencesDialog::pluginsChanged, this, [this]() {
        m_plugins.load();
        updateProtocols();
    });
    connect(dialog, &PreferencesDialog::hostSettingsRequested, this, [this](const QString &host, QWidget *parent) {
        m_hostSettingsEditor->editHost(host, isHostConnected(host), parent);
    });
    // The Hosts page saves host settings without changing the dialog's own.
    connect(dialog, &QDialog::finished, this, &MainWindow::updateAutoReconnect);

    dialog->show();
}

bool MainWindow::isHostConnected(const QString &urlString) const
{
    const QString normalized = QUrl::fromUserInput(urlString).toDisplayString(QUrl::StripTrailingSlash);
    const QList<RemoteView *> views = remoteViewList();
    return std::any_of(views.cbegin(), views.cend(), [&normalized](RemoteView *view) {
        return view->url().toDisplayString(QUrl::StripTrailingSlash) == normalized;
    });
}

void MainWindow::applyHostConfiguration(const QString &urlString)
{
    Settings::self()->config()->sync();
    updateAutoReconnect();

    const QString normalized = QUrl::fromUserInput(urlString).toDisplayString(QUrl::StripTrailingSlash);
    bool updatedOpenView = false;
    for (RemoteView *view : remoteViewList()) {
        if (view->url().toDisplayString(QUrl::StripTrailingSlash) == normalized) {
            view->updateConfiguration();
            updatedOpenView = true;
        }
    }
    if (updatedOpenView) {
        m_sessionActions->updateZoomActions();
    }
}

void MainWindow::updateConfiguration()
{
    if (!Settings::showStatusBar()) {
        statusBar()->hide();
    } else {
        statusBar()->showMessage({}); // force creation of statusbar
    }

    updateTabBarVisibility();
    m_tabWidget->setTabPosition((QTabWidget::TabPosition)Settings::tabPosition());
    m_tabWidget->setTabsClosable(Settings::tabCloseButton());
    updateNewConnectionTabCloseButton();

    disconnect(m_tabWidget, &TabbedViewWidget::mouseMiddleClick, this, &MainWindow::closeTab); // just be sure it is not connected twice
    if (Settings::tabMiddleClick()) {
        connect(m_tabWidget, &TabbedViewWidget::mouseMiddleClick, this, &MainWindow::closeTab);
    }

    if (Settings::systemTrayIcon() && !m_systemTrayIcon) {
        m_systemTrayIcon = new SystemTrayIcon(this);
    } else if (!Settings::systemTrayIcon()) {
        delete m_systemTrayIcon;
        m_systemTrayIcon = nullptr;
    }

    for (ConnectionTab *tab : connectionTabs()) {
        tab->setBackgroundColor(Settings::backgroundColor());
    }

    m_newConnectionPage->setProtocol(Settings::defaultProtocol());

    updateAutoReconnect();

    // Send update configuration message to all views
    for (RemoteView *view : remoteViewList()) {
        view->updateConfiguration();
    }
    m_sessionActions->updateZoomActions();
    updateKeyboardState();
}

void MainWindow::quit(bool systemEvent)
{
    // qApp->quit() below closes the window, which gets here again
    if (m_quitting) {
        return;
    }

    const bool haveRemoteConnections = !remoteViewList().isEmpty();
    if (systemEvent || !haveRemoteConnections
        || KMessageBox::warningContinueCancel(this,
                                              i18n("Are you sure you want to quit the KDE Remote Desktop Client?"),
                                              i18n("Confirm Quit"),
                                              KStandardGuiItem::quit(),
                                              KStandardGuiItem::cancel(),
                                              QStringLiteral("DoNotAskBeforeExit"))
            == KMessageBox::Continue) {
        m_quitting = true;

        if (Settings::rememberSessions()) {
            QStringList list;
            for (ConnectionTab *tab : connectionTabs()) {
                const QUrl url = tab->view() ? tab->view()->url() : tab->url();
                list.append(url.toDisplayString(QUrl::StripTrailingSlash));
            }
            // A tab may have opened one meanwhile, after its plugin was enabled
            for (const QString &url : std::as_const(m_unopenedSessions)) {
                if (!list.contains(url)) {
                    list.append(url);
                }
            }
            Settings::setOpenSessions(list);
        }

        if (isFullScreen()) {
            // Use the normal exit path before saving the windowed settings.
            switchFullscreen();
            if (autoSaveSettings()) {
                saveAutoSaveSettings();
            }
        }

        saveHostPrefs();

        // Release all first, so quitting is not reported as unexpected.
        const QList<RemoteView *> views = remoteViewList();
        for (ConnectionTab *tab : connectionTabs()) {
            tab->releaseView();
        }
        for (RemoteView *view : views) {
            view->startQuitting();
        }

        Settings::self()->save();

        qApp->quit();
    }
}

void MainWindow::configureNotifications()
{
    KNotifyConfigWidget::configure(this);
}

void MainWindow::showMenubar()
{
    if (m_menubarAction->isChecked()) {
        menuBar()->show();
    } else {
        menuBar()->hide();
    }
}

void MainWindow::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::WindowStateChange) {
        auto *stateEvent = static_cast<QWindowStateChangeEvent *>(event);
        const bool wasFullScreen = stateEvent->oldState() & Qt::WindowFullScreen;
        const bool nowFullScreen = windowState() & Qt::WindowFullScreen;
        const bool wasMinimized = stateEvent->oldState() & Qt::WindowMinimized;
        const bool nowMinimized = windowState() & Qt::WindowMinimized;

        if (!wasMinimized && nowMinimized && (wasFullScreen || nowFullScreen)) {
            for (RemoteView *view : remoteViewList()) {
                view->setFullscreenMinimized(true);
            }
        }

        if (wasMinimized && !nowMinimized) {
            for (RemoteView *view : remoteViewList()) {
                view->setFullscreenMinimized(false);
            }
        }

        if (wasFullScreen != nowFullScreen) {
            applyFullscreenState(nowFullScreen);
        }
    } else if (event->type() == QEvent::ActivationChange) {
        // Don't capture the keyboard again when the window comes back, so Alt+Tab keeps
        // working until the user types or clicks into the session.
        if (!isActiveWindow()) {
            RemoteView *view = currentRemoteView();
            QWidget *anchor = sessionFocusAnchor();
            if (view && anchor && focusWidget() == view && view->status() == RemoteView::Connected && !view->viewOnly()) {
                anchor->setFocus(Qt::ActiveWindowFocusReason);
                m_keyboardParked = true;
            }
        }
        // Some window managers restore a minimized full-screen window by
        // activating it without exposing a useful WindowStateChange. Check
        // on the next event-loop iteration, once the active state is final.
        QTimer::singleShot(0, this, [this]() {
            if (!isActiveWindow()) {
                return;
            }

            for (RemoteView *view : remoteViewList()) {
                view->setFullscreenMinimized(false);
            }
        });
    }
    KXmlGuiWindow::changeEvent(event);
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (event->spontaneous()) { // Returns true if the event originated outside the application (a system event); otherwise returns false.
        event->ignore();
        if (Settings::systemTrayIcon()) {
            hide(); // just hide the mainwindow, keep it in systemtray
        } else {
            quit();
        }
    } else {
        quit(true);
    }
}

void MainWindow::saveProperties(KConfigGroup &group)
{
    qCDebug(KRDC);
    KMainWindow::saveProperties(group);
    saveHostPrefs();
}

void MainWindow::saveHostPrefs()
{
    Settings::self()->config()->sync();
}

void MainWindow::updateTabBarVisibility()
{
    m_tabWidget->tabBar()->setHidden((m_tabWidget->count() <= 1 && !Settings::showTabBar()) || isFullScreen());
}

void MainWindow::tabChanged(int index)
{
    qCDebug(KRDC) << index;

    updateTabBarVisibility();

    QWidget *focus = focusWidget();
    QWidget *page = m_tabWidget->currentWidget();
    if (page && (!focus || page == focus || page->isAncestorOf(focus))) {
        focusCurrentPage(Qt::OtherFocusReason);
    }

    const QString tabTitle = m_tabWidget->tabText(index).remove(QLatin1Char('&'));
    setCaption(tabTitle == i18n("New Connection") ? QString() : tabTitle);

    updateActionStatus();
    updateKeyboardState();
}

void MainWindow::newConnectionPage(bool clearInput)
{
    const int indexOfNewConnectionPage = m_tabWidget->indexOf(m_newConnectionPage);
    if (indexOfNewConnectionPage >= 0) {
        m_tabWidget->setCurrentIndex(indexOfNewConnectionPage);
    } else {
        const int index = m_tabWidget->addTab(m_newConnectionPage, i18n("New Connection"));
        m_tabWidget->setCurrentIndex(index);
        updateNewConnectionTabCloseButton();
    }
    if (clearInput) {
        m_newConnectionPage->clearAddress();
    }
    m_newConnectionPage->selectAddress();
}

QList<ConnectionTab *> MainWindow::connectionTabs() const
{
    QList<ConnectionTab *> tabs;
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        if (auto *tab = qobject_cast<ConnectionTab *>(m_tabWidget->widget(i))) {
            tabs.append(tab);
        }
    }
    return tabs;
}

QList<RemoteView *> MainWindow::remoteViewList() const
{
    QList<RemoteView *> views;
    for (ConnectionTab *tab : connectionTabs()) {
        if (RemoteView *view = tab->view()) {
            views.append(view);
        }
    }
    return views;
}

RemoteView *MainWindow::currentRemoteView() const
{
    const auto *tab = qobject_cast<ConnectionTab *>(m_tabWidget->currentWidget());
    return tab ? tab->view() : nullptr;
}

void MainWindow::createDockWidget()
{
    m_remoteDesktopsDockWidget = new QDockWidget(this);
    QWidget *remoteDesktopsDockLayoutWidget = new QWidget(m_remoteDesktopsDockWidget);
    QVBoxLayout *remoteDesktopsDockLayout = new QVBoxLayout(remoteDesktopsDockLayoutWidget);
    m_remoteDesktopsDockWidget->setObjectName(QStringLiteral("remoteDesktopsDockWidget")); // required for saving position / state
    m_remoteDesktopsDockWidget->setWindowTitle(i18n("Remote Desktops"));
    QFontMetrics fontMetrics(m_remoteDesktopsDockWidget->font());
    m_remoteDesktopsDockWidget->setMinimumWidth(fontMetrics.horizontalAdvance(QStringLiteral("vnc://192.168.100.100:6000")));
    QAction *dockAction = actionCollection()->addAction(QStringLiteral("remote_desktop_dockwidget"), m_remoteDesktopsDockWidget->toggleViewAction());
    dockAction->setIcon(QIcon::fromTheme(QStringLiteral("view-sidetree")));
    actionCollection()->setDefaultShortcut(dockAction, Qt::CTRL | Qt::SHIFT | Qt::Key_D);

    m_remoteDesktopsModel = new RemoteDesktopsModel(this, m_bookmarkManager->store());
    auto *connectionList =
        new ConnectionListView(m_remoteDesktopsModel, m_bookmarkManager->store(), ConnectionListView::Style::NamesOnly, remoteDesktopsDockLayoutWidget);
    connect(connectionList, &ConnectionListView::connectRequested, this, &MainWindow::openFromConnectionList);
    connect(connectionList, &ConnectionListView::settingsRequested, this, [this](const QString &url) {
        showSettingsDialog(url);
    });

    KLineEdit *filterLineEdit = new KLineEdit(remoteDesktopsDockLayoutWidget);
    filterLineEdit->setPlaceholderText(i18n("Filter"));
    filterLineEdit->setAccessibleName(i18nc("@label:textbox", "Filter remote desktops"));
    filterLineEdit->setClearButtonEnabled(true);
    connect(filterLineEdit, &QLineEdit::textChanged, connectionList, &ConnectionListView::setFilter);
    remoteDesktopsDockLayout->addWidget(filterLineEdit);
    remoteDesktopsDockLayout->addWidget(connectionList);
    m_remoteDesktopsDockWidget->setWidget(remoteDesktopsDockLayoutWidget);
    m_remoteDesktopsDockWidget->setFocusProxy(filterLineEdit);
    QWidget::setTabOrder(filterLineEdit, connectionList);
    connect(dockAction, &QAction::triggered, filterLineEdit, [filterLineEdit](bool show) {
        if (show) {
            filterLineEdit->setFocus(Qt::ShortcutFocusReason);
        }
    });
    addDockWidget(Qt::LeftDockWidgetArea, m_remoteDesktopsDockWidget);
    m_remoteDesktopsDockWidget->hide();
}

void MainWindow::handleConnectionError(ConnectionTab *tab, const ConnectionError &error)
{
    RemoteView *view = tab->view();
    ConnectionStatusWidget *statusWidget = tab->statusWidget();
    // Only the first fatal error is the cause; the rest come from tearing down.
    if (!view || statusWidget->hasFatalError() || view->canceledByUser()) {
        qCDebug(KRDC) << "Ignoring error" << error.title << error.message;
        return;
    }

    const bool hadFocus = view == focusWidget() || statusWidget->isAncestorOf(focusWidget());
    statusWidget->show();
    statusWidget->raise();
    statusWidget->setError(error);
    if (hadFocus && view == currentRemoteView()) {
        focusCurrentPage(Qt::OtherFocusReason);
    }
    m_tabWidget->setTabIcon(m_tabWidget->indexOf(tab), QIcon::fromTheme(QStringLiteral("dialog-error")));

    if (view == currentRemoteView()) {
        m_newConnectionPage->setAddress(view->url());
    }

    if (error.fatal) {
        statusWidget->setAutoReconnect(HostSettings::autoReconnect(HostSettingsEditor::configGroup(view->url())));
        // Not inside the backend's signal emission.
        QTimer::singleShot(0, tab, [this, tab]() {
            detachRemoteView(tab);
        });
    }
}

ConnectionError MainWindow::unexplainedDisconnect(const ConnectionStatusWidget *statusWidget) const
{
    if (statusWidget->wasConnected()) {
        return ConnectionError::create(ConnectionError::Stage::SessionEnded, i18nc("@label", "The remote computer may have shut down or restarted."));
    }

    ConnectionError error = ConnectionError::create(ConnectionError::Stage::Unknown);
    error.title = i18nc("@title connection error", "Closed before the session started");
    return error;
}

void MainWindow::reconnectInTab(ConnectionTab *tab, bool promptForSettings, int autoReconnectAttempt)
{
    if (m_tabWidget->indexOf(tab) < 0) {
        return;
    }

    const QUrl url = tab->url();
    const QString tabName = connectionName(tab, url);

    if (RemoteView *view = tab->releaseView()) {
        view->startQuitting();
    }

    const QPointer<ConnectionTab> oldTab(tab);
    if (openConnection(url, false, tabName, tab, promptForSettings, autoReconnectAttempt) && oldTab) {
        m_tabWidget->removePage(tab);
        tab->deleteLater();
        // Both tabs were briefly open.
        updateTabBarVisibility();
    }
}

QString MainWindow::connectionName(QWidget *tab, const QUrl &url) const
{
    const QString name = m_tabWidget->tabText(m_tabWidget->indexOf(tab)).remove(QLatin1Char('&'));
    return name == url.toDisplayString(QUrl::StripTrailingSlash) ? QString() : name;
}

void MainWindow::updateAutoReconnect()
{
    for (ConnectionTab *tab : connectionTabs()) {
        tab->statusWidget()->setAutoReconnect(HostSettings::autoReconnect(HostSettingsEditor::configGroup(tab->url())));
    }
    updateActionStatus();
}

void MainWindow::setHostAutoReconnect(const QUrl &url, bool reconnect)
{
    if (!url.isValid()) {
        return;
    }
    HostSettings::setAutoReconnect(HostSettingsEditor::configGroup(url), reconnect);
    Settings::self()->config()->sync();
    updateAutoReconnect();
}
