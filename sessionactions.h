/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2009-2010 Tony Murray <murraytony@gmail.com>
    SPDX-FileCopyrightText: 2021 Rafał Lalik <rafallalik@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef SESSIONACTIONS_H
#define SESSIONACTIONS_H

#include "hostsettings.h"

#include <QObject>
#include <QPointer>
#include <QUrl>

class ConnectionTab;
class RemoteView;
class ZoomSliderAction;

class KActionCollection;
class KActionMenu;

class QAction;
class QActionGroup;

/** The actions that change, or send something to, the remote desktop of the current tab. */
class SessionActions : public QObject
{
    Q_OBJECT
public:
    SessionActions(KActionCollection *collection, QObject *parent);

    /**
     * Sets the tab the actions act on, or null if the current tab is not a connection, and updates
     * the actions. Call it again when the tab loses its view.
     */
    void setTab(ConnectionTab *tab);

    /** Call when something else changed the zoom of the view. */
    void updateZoomActions();

    /** The zoom saved in @p settings, limited to what the actions offer. */
    static qreal savedZoom(const HostSettings *settings);

Q_SIGNALS:
    /** An action changed the host settings of the view, which are not saved yet. */
    void hostSettingsChanged();
    /** Like hostSettingsChanged(), but every view of the host at @p url needs to apply the change. */
    void clipboardSharingChanged(const QUrl &url);
    void viewOnlyChanged();
    /** Something to tell the user for @p timeout ms. */
    void messageRequested(const QString &text, int timeout);

private:
    void setupZoomActions(KActionCollection *collection);
    void setupSendKeysActions(KActionCollection *collection);
    // Shows the zoom, or how it fits, on the zoom button
    void showZoomLevel(bool scaled, HostSettings::Fit fit, qreal zoom);
    void updateSendKeysActions();

    RemoteView *currentView() const;
    bool isFullScreen() const;

    void takeScreenshot();
    void setViewOnly(bool viewOnly);
    void setClipboardSharing(bool share);
    void setShowLocalCursor(bool show);
    void sendKeyCombination(QKeyCombination combination);
    void typeClipboardText();
    // Asks the user if typing @p text could surprise them
    bool confirmTyping(const QString &text);
    void typingFinished(int skipped);

    void setFitToWindow(bool fit);
    // Keeps the zoom fitting the width or height of the window, turning off Fit to Window
    void setFit(HostSettings::Fit fit);
    // Shows the remote desktop at a fixed @p zoom, turning off Fit to Window. Saved to the host settings if @p save.
    void setZoom(qreal zoom, bool save = true);
    void zoomStep(bool zoomIn);
    // These apply a setting to the tab and remember it for the current window mode, without saving
    void storeScaling(bool scale);
    void storeFit(HostSettings::Fit fit);

    QPointer<ConnectionTab> m_tab;

    QAction *m_screenshotAction;
    QAction *m_viewOnlyAction;
    QAction *m_clipboardSharingAction;
    QAction *m_localCursorAction;

    KActionMenu *m_zoomMenu;
    ZoomSliderAction *m_zoomSlider;
    QAction *m_zoomInAction;
    QAction *m_zoomOutAction;
    QAction *m_actualSizeAction;
    QAction *m_fitToWindowAction;
    QAction *m_fitWidthAction;
    QAction *m_fitHeightAction;

    QActionGroup *m_sendKeysActions; // Send Keys and its entries
    QAction *m_typeClipboardAction;
};

#endif
