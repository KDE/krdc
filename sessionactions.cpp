/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2009-2010 Tony Murray <murraytony@gmail.com>
    SPDX-FileCopyrightText: 2021 Rafał Lalik <rafallalik@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "sessionactions.h"
#include "connectiontab.h"
#include "krdc_debug.h"
#include "remoteview.h"
#include "zoomslideraction.h"

#include <KActionCollection>
#include <KActionMenu>
#include <KFormat>
#include <KLocalizedString>
#include <KMessageBox>
#include <KStandardShortcut>

#include <QActionGroup>
#include <QClipboard>
#include <QGuiApplication>
#include <QIcon>
#include <QKeySequence>
#include <QMenu>
#include <QToolButton>

#include <algorithm>
#include <array>
#include <chrono>
#include <iterator>
#include <optional>

namespace
{
// Steps of Zoom In and Zoom Out, relative to the actual size of the remote desktop
constexpr std::array zoomLevels{0.25, 0.33, 0.5, 0.67, 0.75, 0.8, 0.9, 1.0, 1.1, 1.25, 1.5, 1.75, 2.0, 3.0, 4.0};

// The next level above or below @p current, which can be between levels while fitting
std::optional<qreal> nextZoomLevel(qreal current, bool zoomIn)
{
    constexpr qreal tolerance = 0.005;
    if (zoomIn) {
        const auto above = std::upper_bound(zoomLevels.begin(), zoomLevels.end(), current + tolerance);
        return above != zoomLevels.end() ? std::optional(*above) : std::nullopt;
    }
    const auto notBelow = std::lower_bound(zoomLevels.begin(), zoomLevels.end(), current - tolerance);
    return notBelow != zoomLevels.begin() ? std::optional(*std::prev(notBelow)) : std::nullopt;
}

QAction *addAction(KActionCollection *collection, const QString &name, const QString &icon, const QString &text)
{
    QAction *action = collection->addAction(name);
    action->setIcon(QIcon::fromTheme(icon));
    action->setText(text);
    return action;
}

QAction *addToggleAction(KActionCollection *collection, const QString &name, const QString &icon, const QString &text)
{
    QAction *action = addAction(collection, name, icon, text);
    action->setCheckable(true);
    return action;
}

void setActionStatus(QAction *action, bool enabled, bool visible, bool checked)
{
    action->setEnabled(enabled);
    action->setVisible(visible);
    action->setChecked(checked);
}

// The text on the clipboard as typeText() takes it
QString clipboardTextToType()
{
    QString text = QGuiApplication::clipboard()->text();
    text.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    // A copied line often ends with a line break, which would also press Enter
    while (text.endsWith(QLatin1Char('\n'))) {
        text.chop(1);
    }
    return text;
}

// What the user should know before typing @p text, if anything
QStringList typingWarnings(const QString &text)
{
    QStringList warnings;
    const int lines = text.count(QLatin1Char('\n')) + 1;
    if (lines > 1) {
        warnings << i18ncp("@info",
                           "The text has %1 line. Typing it presses Enter after each line, which can run commands.",
                           "The text has %1 lines. Typing it presses Enter after each line, which can run commands.",
                           lines);
    }
    const int characters = text.toUcs4().size();
    const auto duration = characters * RemoteConnection::typingInterval;
    if (duration >= std::chrono::minutes(1)) {
        warnings << i18ncp("@info %2 is a duration such as 2 hours and 5 minutes",
                           "Typing %1 character takes %2.",
                           "Typing %1 characters takes %2.",
                           characters,
                           KFormat().formatSpelloutDuration(duration.count()));
    }
    return warnings;
}
}

SessionActions::SessionActions(KActionCollection *collection, QObject *parent)
    : QObject(parent)
{
    m_screenshotAction = addAction(collection, QStringLiteral("take_screenshot"), QStringLiteral("camera-photo"), i18n("Copy Screenshot to Clipboard"));
    m_screenshotAction->setIconText(i18n("Screenshot"));
    KActionCollection::setDefaultShortcut(m_screenshotAction, Qt::CTRL | Qt::SHIFT | Qt::Key_S);
    connect(m_screenshotAction, &QAction::triggered, this, &SessionActions::takeScreenshot);

    m_viewOnlyAction = addToggleAction(collection, QStringLiteral("view_only"), QStringLiteral("document-preview"), i18n("View Only"));
    m_viewOnlyAction->setToolTip(i18nc("@info:tooltip", "Watch the remote desktop without sending it keyboard or mouse input"));
    connect(m_viewOnlyAction, &QAction::triggered, this, &SessionActions::setViewOnly);

    m_clipboardSharingAction = addToggleAction(collection, QStringLiteral("clipboard_sharing"), QStringLiteral("edit-copy"), i18n("Clipboard Sharing"));
    m_clipboardSharingAction->setToolTip(i18nc("@info:tooltip", "Share the clipboard between this computer and the remote desktop"));
    connect(m_clipboardSharingAction, &QAction::triggered, this, &SessionActions::setClipboardSharing);

    m_localCursorAction = addToggleAction(collection, QStringLiteral("show_local_cursor"), QStringLiteral("input-mouse"), i18n("Show Local Cursor"));
    m_localCursorAction->setIconText(i18n("Local Cursor"));
    connect(m_localCursorAction, &QAction::triggered, this, &SessionActions::setShowLocalCursor);

    setupZoomActions(collection);
    setupSendKeysActions(collection);

    // Icon only on toolbars with text beside icons, so the toolbar fits small windows
    for (QAction *action : {m_screenshotAction, m_viewOnlyAction, m_clipboardSharingAction, m_localCursorAction, m_zoomInAction, m_zoomOutAction}) {
        action->setPriority(QAction::LowPriority);
    }
}

void SessionActions::setupZoomActions(KActionCollection *collection)
{
    m_fitToWindowAction = addToggleAction(collection, QStringLiteral("scale"), QStringLiteral("zoom-fit-best"), i18n("Fit to Window"));
    m_fitToWindowAction->setToolTip(i18nc("@info:tooltip", "Scale the remote desktop to fit the window"));
    KActionCollection::setDefaultShortcut(m_fitToWindowAction, Qt::CTRL | Qt::Key_9);
    connect(m_fitToWindowAction, &QAction::triggered, this, &SessionActions::setFitToWindow);

    m_fitWidthAction = addToggleAction(collection, QStringLiteral("fit_width"), QStringLiteral("zoom-fit-width"), i18n("Fit to Width"));
    m_fitWidthAction->setToolTip(i18nc("@info:tooltip", "Zoom the remote desktop to fit the width of the window"));
    connect(m_fitWidthAction, &QAction::triggered, this, [this](bool checked) {
        setFit(checked ? HostSettings::Fit::Width : HostSettings::Fit::None);
    });

    m_fitHeightAction = addToggleAction(collection, QStringLiteral("fit_height"), QStringLiteral("zoom-fit-height"), i18n("Fit to Height"));
    m_fitHeightAction->setToolTip(i18nc("@info:tooltip", "Zoom the remote desktop to fit the height of the window"));
    connect(m_fitHeightAction, &QAction::triggered, this, [this](bool checked) {
        setFit(checked ? HostSettings::Fit::Height : HostSettings::Fit::None);
    });

    // Not KStandardAction, which would add a View menu duplicating Session > Zoom
    m_zoomInAction = addAction(collection, QStringLiteral("zoom_in"), QStringLiteral("zoom-in"), i18n("Zoom In"));
    KActionCollection::setDefaultShortcuts(m_zoomInAction, KStandardShortcut::zoomIn());
    connect(m_zoomInAction, &QAction::triggered, this, [this]() {
        zoomStep(true);
    });
    m_zoomOutAction = addAction(collection, QStringLiteral("zoom_out"), QStringLiteral("zoom-out"), i18n("Zoom Out"));
    KActionCollection::setDefaultShortcuts(m_zoomOutAction, KStandardShortcut::zoomOut());
    connect(m_zoomOutAction, &QAction::triggered, this, [this]() {
        zoomStep(false);
    });
    m_actualSizeAction = addAction(collection, QStringLiteral("zoom_original"), QStringLiteral("zoom-original"), i18n("Actual Size"));
    KActionCollection::setDefaultShortcuts(m_actualSizeAction, KStandardShortcut::shortcut(KStandardShortcut::ActualSize));
    connect(m_actualSizeAction, &QAction::triggered, this, [this]() {
        setZoom(1.0);
    });

    // Not in the action collection, as it only fits in menus
    m_zoomSlider = new ZoomSliderAction(m_zoomOutAction, m_zoomInAction, {zoomLevels.begin(), zoomLevels.end()}, this);
    connect(m_zoomSlider, &ZoomSliderAction::zoomRequested, this, &SessionActions::setZoom);

    // Shows the current zoom
    m_zoomMenu = new KActionMenu(QIcon::fromTheme(QStringLiteral("zoom-fit-best")), i18n("Zoom"), collection);
    m_zoomMenu->setPopupMode(QToolButton::InstantPopup);
    collection->addAction(QStringLiteral("zoom"), m_zoomMenu);
    m_zoomMenu->addAction(m_zoomSlider);
    m_zoomMenu->addAction(m_zoomInAction);
    m_zoomMenu->addAction(m_zoomOutAction);
    m_zoomMenu->addAction(m_actualSizeAction);
    m_zoomMenu->addSeparator();
    m_zoomMenu->addAction(m_fitToWindowAction);
    m_zoomMenu->addAction(m_fitWidthAction);
    m_zoomMenu->addAction(m_fitHeightAction);
    // The fitted zoom changes with the window size
    connect(m_zoomMenu->menu(), &QMenu::aboutToShow, this, &SessionActions::updateZoomActions);
}

void SessionActions::setupSendKeysActions(KActionCollection *collection)
{
    // Combinations this computer would otherwise handle. The group toggles them and their shortcuts.
    m_sendKeysActions = new QActionGroup(this);
    m_sendKeysActions->setExclusionPolicy(QActionGroup::ExclusionPolicy::None);
    auto *sendKeysMenu = new KActionMenu(QIcon::fromTheme(QStringLiteral("input-keyboard")), i18n("Send Key Combination"), collection);
    sendKeysMenu->setIconText(i18nc("@action:button Send a key combination to the remote desktop", "Send Keys"));
    sendKeysMenu->setPopupMode(QToolButton::InstantPopup);
    collection->addAction(QStringLiteral("send_keys"), sendKeysMenu);
    m_sendKeysActions->addAction(sendKeysMenu);

    const auto addToMenu = [this](KActionMenu *menu, QAction *action) {
        menu->addAction(action);
        m_sendKeysActions->addAction(action);
    };
    const auto addCombination = [this, collection, addToMenu](KActionMenu *menu, const QString &name, QKeyCombination combination) {
        QAction *action = collection->addAction(name);
        action->setText(
            i18nc("@action %1 is a key combination, such as Ctrl+Alt+Del", "Send %1", QKeySequence(combination).toString(QKeySequence::NativeText)));
        connect(action, &QAction::triggered, this, [this, combination]() {
            sendKeyCombination(combination);
        });
        addToMenu(menu, action);
        return action;
    };

    m_typeClipboardAction = collection->addAction(QStringLiteral("type_clipboard"));
    m_typeClipboardAction->setText(i18n("Type Clipboard Text"));
    connect(m_typeClipboardAction, &QAction::triggered, this, &SessionActions::typeClipboardText);
    addToMenu(sendKeysMenu, m_typeClipboardAction);
    sendKeysMenu->addSeparator();

    QAction *ctrlAltDelAction = addCombination(sendKeysMenu, QStringLiteral("send_ctrl_alt_del"), Qt::CTRL | Qt::ALT | Qt::Key_Delete);
    KActionCollection::setDefaultShortcut(ctrlAltDelAction, Qt::CTRL | Qt::ALT | Qt::Key_End);
    addCombination(sendKeysMenu, QStringLiteral("send_meta"), QKeyCombination(Qt::Key_Meta));
    addCombination(sendKeysMenu, QStringLiteral("send_print"), QKeyCombination(Qt::Key_Print));

    // Rarely needed, so in a submenu
    auto *terminalMenu = new KActionMenu(QIcon::fromTheme(QStringLiteral("utilities-terminal")), i18n("Virtual Terminal"), sendKeysMenu);
    addToMenu(sendKeysMenu, terminalMenu);
    for (int i = 0; i < 12; ++i) {
        addCombination(terminalMenu, QStringLiteral("send_ctrl_alt_f%1").arg(i + 1), Qt::CTRL | Qt::ALT | Qt::Key(Qt::Key_F1 + i));
    }
}

RemoteView *SessionActions::currentView() const
{
    return m_tab ? m_tab->view() : nullptr;
}

bool SessionActions::isFullScreen() const
{
    return m_tab->window()->isFullScreen();
}

void SessionActions::setTab(ConnectionTab *tab)
{
    m_tab = tab;
    RemoteView *view = currentView();
    const bool hasView = view != nullptr;
    if (hasView) {
        connect(view->connection(), &RemoteConnection::typingStarted, this, &SessionActions::updateSendKeysActions, Qt::UniqueConnection);
        connect(view->connection(), &RemoteConnection::typingFinished, this, &SessionActions::typingFinished, Qt::UniqueConnection);
    }

    // Disabled without a session, so the toolbar keeps its layout; hidden if the protocol lacks support
    m_screenshotAction->setEnabled(hasView);
    setActionStatus(m_viewOnlyAction, hasView, !hasView || view->connection()->supportsViewOnly(), hasView && view->connection()->viewOnly());
    setActionStatus(m_clipboardSharingAction,
                    hasView,
                    !hasView || view->connection()->supportsClipboardSharing(),
                    hasView && view->connection()->hostSettings()->clipboardSharing());
    setActionStatus(m_localCursorAction,
                    hasView,
                    !hasView || view->connection()->supportsLocalCursor(),
                    hasView && view->localCursorState() == RemoteView::CursorOn);

    updateZoomActions();
    updateSendKeysActions();
}

void SessionActions::updateZoomActions()
{
    const RemoteView *view = currentView();
    const bool hasView = view != nullptr;
    const bool scaled = hasView && view->scaling();
    const HostSettings::Fit fit = hasView && !scaled ? m_tab->fit() : HostSettings::Fit::None;
    const bool fitting = scaled || fit != HostSettings::Fit::None;
    const qreal zoom = hasView ? view->zoomFactor() : 1.0;

    m_zoomMenu->setEnabled(hasView);
    m_zoomMenu->setVisible(!hasView || view->connection()->supportsScaling());
    showZoomLevel(scaled, fit, zoom);
    m_zoomSlider->setZoom(hasView && fitting ? view->currentZoom() : zoom);

    setActionStatus(m_fitToWindowAction, hasView, true, scaled);
    setActionStatus(m_fitWidthAction, hasView, true, fit == HostSettings::Fit::Width);
    setActionStatus(m_fitHeightAction, hasView, true, fit == HostSettings::Fit::Height);
    // The fitted size changes with the window, so zoomStep() finds the next level when used
    m_zoomInAction->setEnabled(hasView && (fitting || nextZoomLevel(zoom, true)));
    m_zoomOutAction->setEnabled(hasView && (fitting || nextZoomLevel(zoom, false)));
    m_actualSizeAction->setEnabled(hasView && (fitting || !qFuzzyCompare(zoom, 1.0)));
}

void SessionActions::showZoomLevel(bool scaled, HostSettings::Fit fit, qreal zoom)
{
    QString icon = QStringLiteral("zoom");
    QString level = i18nc("@action:button zoom level, %1 is a percentage", "%1%", qRound(zoom * 100));
    if (scaled) {
        icon = QStringLiteral("zoom-fit-best");
        level = i18nc("@action:button zoom level", "Fit");
    } else if (fit == HostSettings::Fit::Width) {
        icon = QStringLiteral("zoom-fit-width");
        level = i18nc("@action:button zoom level", "Fit Width");
    } else if (fit == HostSettings::Fit::Height) {
        icon = QStringLiteral("zoom-fit-height");
        level = i18nc("@action:button zoom level", "Fit Height");
    }
    m_zoomMenu->setIcon(QIcon::fromTheme(icon));
    m_zoomMenu->setIconText(level);
    m_zoomMenu->setToolTip(i18nc("@info:tooltip %1 is a zoom level, such as Fit or 150%", "Zoom: %1", level));
}

void SessionActions::updateSendKeysActions()
{
    const RemoteView *view = currentView();
    m_sendKeysActions->setEnabled(view && !view->connection()->viewOnly());

    if (view && view->connection()->isTyping()) {
        m_typeClipboardAction->setText(i18nc("@action", "Stop Typing"));
        m_typeClipboardAction->setIcon(QIcon::fromTheme(QStringLiteral("process-stop")));
        m_typeClipboardAction->setToolTip(i18nc("@info:tooltip", "Stop typing the clipboard text"));
    } else {
        m_typeClipboardAction->setText(i18n("Type Clipboard Text"));
        m_typeClipboardAction->setIcon(QIcon::fromTheme(QStringLiteral("edit-paste")));
        m_typeClipboardAction->setToolTip(
            i18nc("@info:tooltip", "Type the text on the clipboard, for login screens and other places where pasting does not work"));
    }
}

qreal SessionActions::savedZoom(const HostSettings *settings)
{
    return std::clamp(settings->zoomFactor() / 100.0, zoomLevels.front(), zoomLevels.back());
}

void SessionActions::takeScreenshot()
{
    RemoteView *view = currentView();
    if (!view) {
        return;
    }

    QGuiApplication::clipboard()->setPixmap(view->takeScreenshot());
    Q_EMIT messageRequested(i18nc("@info", "Screenshot copied to the clipboard."), 3000);
}

void SessionActions::setViewOnly(bool viewOnly)
{
    qCDebug(KRDC) << viewOnly;

    RemoteView *view = currentView();
    if (!view) {
        return;
    }

    view->connection()->setViewOnly(viewOnly);
    view->connection()->hostSettings()->setViewOnly(viewOnly);
    Q_EMIT hostSettingsChanged();
    updateSendKeysActions();
    Q_EMIT viewOnlyChanged();
}

void SessionActions::setClipboardSharing(bool share)
{
    qCDebug(KRDC) << share;

    RemoteView *view = currentView();
    if (!view) {
        return;
    }

    view->connection()->hostSettings()->setClipboardSharing(share);
    Q_EMIT clipboardSharingChanged(view->connection()->url());
}

void SessionActions::setShowLocalCursor(bool show)
{
    qCDebug(KRDC) << show;

    RemoteView *view = currentView();
    if (!view) {
        return;
    }

    view->showLocalCursor(show ? RemoteView::CursorOn : RemoteView::CursorOff);
    view->connection()->hostSettings()->setShowLocalCursor(show);
    Q_EMIT hostSettingsChanged();
}

void SessionActions::sendKeyCombination(QKeyCombination combination)
{
    if (RemoteView *view = currentView()) {
        view->connection()->sendKeyCombination(combination);
        view->setFocus();
    }
}

void SessionActions::typeClipboardText()
{
    RemoteView *view = currentView();
    if (!view) {
        return;
    }
    if (view->connection()->isTyping()) {
        view->connection()->stopTyping();
        return;
    }

    const QString text = clipboardTextToType();
    if (text.isEmpty()) {
        Q_EMIT messageRequested(i18nc("@info", "The clipboard contains no text."), 3000);
        return;
    }

    // The connection can end, and delete the view, while the user decides
    const QPointer<RemoteView> guard(view);
    const bool confirmed = confirmTyping(text);
    if (guard.isNull() || (confirmed && view->connection()->status() != RemoteConnection::Connected)) {
        return;
    }
    if (confirmed) {
        view->connection()->typeText(text);
    }
    view->setFocus();
}

bool SessionActions::confirmTyping(const QString &text)
{
    const QStringList warnings = typingWarnings(text);
    return warnings.isEmpty()
        || KMessageBox::warningContinueCancel(m_tab->window(),
                                              warnings.join(QLatin1String("\n\n")),
                                              i18nc("@title:window", "Type Clipboard Text"),
                                              KGuiItem(i18nc("@action:button", "Type Text"), QStringLiteral("edit-paste")))
        == KMessageBox::Continue;
}

void SessionActions::typingFinished(int skipped)
{
    updateSendKeysActions();
    const RemoteView *view = currentView();
    if (skipped > 0 && view && sender() == view->connection()) {
        Q_EMIT messageRequested(i18ncp("@info",
                                       "%1 character could not be typed, because the remote desktop has no key for it.",
                                       "%1 characters could not be typed, because the remote desktop has no key for them.",
                                       skipped),
                                5000);
    }
}

void SessionActions::setFitToWindow(bool fit)
{
    qCDebug(KRDC) << fit;

    if (!currentView()) {
        return;
    }

    storeScaling(fit);
    if (fit) {
        storeFit(HostSettings::Fit::None);
    }

    Q_EMIT hostSettingsChanged();
    updateZoomActions();
}

void SessionActions::setFit(HostSettings::Fit fit)
{
    RemoteView *view = currentView();
    if (!view) {
        return;
    }

    if (fit != HostSettings::Fit::None && view->scaling()) {
        storeScaling(false);
    }
    storeFit(fit);
    // Turning a fit off keeps its zoom
    if (fit == HostSettings::Fit::None) {
        view->connection()->hostSettings()->setZoomFactor(qRound(view->zoomFactor() * 100));
    }

    Q_EMIT hostSettingsChanged();
    updateZoomActions();
}

void SessionActions::setZoom(qreal zoom, bool save)
{
    RemoteView *view = currentView();
    if (!view) {
        return;
    }
    // Dragging the slider repeats levels
    if (!save && !view->scaling() && qFuzzyCompare(zoom, view->zoomFactor())) {
        return;
    }

    view->setZoomFactor(zoom);
    view->connection()->hostSettings()->setZoomFactor(qRound(zoom * 100));
    storeFit(HostSettings::Fit::None);
    if (view->scaling()) {
        setFitToWindow(false); // saves and updates the actions
        return;
    }

    if (save) {
        Q_EMIT hostSettingsChanged();
    }
    updateZoomActions();
}

void SessionActions::zoomStep(bool zoomIn)
{
    if (const RemoteView *view = currentView()) {
        if (const auto zoom = nextZoomLevel(view->currentZoom(), zoomIn)) {
            setZoom(*zoom);
        }
    }
}

void SessionActions::storeScaling(bool scale)
{
    RemoteView *view = m_tab->view();
    view->enableScaling(scale);
    if (isFullScreen()) {
        view->connection()->hostSettings()->setFullscreenScale(scale);
    } else {
        view->connection()->hostSettings()->setWindowedScale(scale);
    }
}

void SessionActions::storeFit(HostSettings::Fit fit)
{
    if (m_tab->fit() == fit) {
        return;
    }
    m_tab->setFit(fit);
    if (isFullScreen()) {
        m_tab->view()->connection()->hostSettings()->setFullscreenFit(fit);
    } else {
        m_tab->view()->connection()->hostSettings()->setWindowedFit(fit);
    }
}
