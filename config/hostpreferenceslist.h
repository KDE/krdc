/*
    SPDX-FileCopyrightText: 2007 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef HOSTPREFERENCESLIST_H
#define HOSTPREFERENCESLIST_H

#include <KConfigGroup>

#include <QPushButton>
#include <QWidget>

class QListWidget;

class HostPreferencesList : public QWidget
{
    Q_OBJECT

public:
    HostPreferencesList(QWidget *parent, const KConfigGroup &hostPrefsConfig);

Q_SIGNALS:
    /** The user wants to edit the settings of @p host. @p parent is for the dialogs. */
    void configureRequested(const QString &host, QWidget *parent);

private Q_SLOTS:
    void readConfig();
    void saveSettings();
    void configureHost();
    void removeHost();
    void selectionChanged();

private:
    KConfigGroup m_hostPrefsConfig;

    QPushButton *configureButton;
    QPushButton *removeButton;
    QListWidget *hostList;
};

#endif // HOSTPREFERENCESLIST_H
