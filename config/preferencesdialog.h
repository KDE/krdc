/*
    SPDX-FileCopyrightText: 2007 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef PREFERENCESDIALOG_H
#define PREFERENCESDIALOG_H

#include <KConfigDialog>

#include <QDialogButtonBox>

class KConfigSkeleton;
class KPluginWidget;

class PreferencesDialog : public KConfigDialog
{
    Q_OBJECT

public:
    PreferencesDialog(QWidget *parent, KConfigSkeleton *skeleton);

Q_SIGNALS:
    void pluginsChanged();
    /** The user wants to edit the settings of @p host. @p parent is for the dialogs. */
    void hostSettingsRequested(const QString &host, QWidget *parent);

protected:
    bool isDefault() override;
    void updateSettings() override;

private Q_SLOTS:
    void loadDefaults();
    void settingsChanged();

private:
    KPluginWidget *m_pluginSelector;
    bool m_settingsChanged;
    void enableButton(QDialogButtonBox::StandardButton standardButton);
};

#endif
