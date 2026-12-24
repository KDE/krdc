/*
    SPDX-FileCopyrightText: 2008 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "systemtrayicon.h"
#include "mainwindow.h"

#include <KActionCollection>
#include <KLocalizedString>

#include <QMenu>

SystemTrayIcon::SystemTrayIcon(MainWindow *parent)
    : KStatusNotifierItem(parent)
    , m_mainWindow(parent)
{
    setIconByName(QStringLiteral("krdc"));
    setStatus(KStatusNotifierItem::Active);
    setCategory(KStatusNotifierItem::ApplicationStatus);

    setToolTipIconByName(QStringLiteral("krdc"));
    setToolTipTitle(i18n("KDE Remote Desktop Client"));

    contextMenu()->addSeparator();
    contextMenu()->addAction(parent->actionCollection()->action(QStringLiteral("bookmark")));
    contextMenu()->addSeparator();

    connect(this, &KStatusNotifierItem::activateRequested, this, &SystemTrayIcon::checkActivatedWindow);
}

void SystemTrayIcon::checkActivatedWindow(bool active)
{
    // make sure the fullscreen window stays fullscreen by restoring the FullScreen state upon restore.
    if (active && associatedWindow() != m_mainWindow->windowHandle()) {
        associatedWindow()->setWindowState(Qt::WindowFullScreen);
    }
}
