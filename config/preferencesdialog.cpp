/*
    SPDX-FileCopyrightText: 2007-2010 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "preferencesdialog.h"
#include "hostpreferenceslist.h"
#include "krdc_debug.h"
#include "ui_general.h"

#include <KConfigSkeleton>
#include <KLocalizedString>
#include <KPluginMetaData>
#include <KPluginWidget>

PreferencesDialog::PreferencesDialog(QWidget *parent, KConfigSkeleton *skeleton)
    : KConfigDialog(parent, QStringLiteral("preferences"), skeleton)
    , m_settingsChanged(false)
{
    QWidget *generalPage = new QWidget(this);
    Ui::General generalUi;
    generalUi.setupUi(generalPage);
    addPage(generalPage, i18nc("General Config", "General"), QStringLiteral("krdc"), i18n("General Configuration"));

    auto *hostPreferencesList = new HostPreferencesList(this, skeleton->config()->group(QStringLiteral("hostpreferences")));
    connect(hostPreferencesList, &HostPreferencesList::configureRequested, this, &PreferencesDialog::hostSettingsRequested);
    addPage(hostPreferencesList, i18n("Hosts"), QStringLiteral("computer"), i18n("Host Configuration"));

    m_pluginSelector = new KPluginWidget();
    const QList<KPluginMetaData> offers = KPluginMetaData::findPlugins(QStringLiteral("krdc"));
    m_pluginSelector->setConfig(KSharedConfig::openConfig()->group(QStringLiteral("Plugins")));
    m_pluginSelector->addPlugins(offers, i18n("Plugins"));
    addPage(m_pluginSelector, i18n("Plugins"), QStringLiteral("preferences-plugin"), i18n("Plugin Configuration"));

    QPushButton *defaultsButton = buttonBox()->button(QDialogButtonBox::RestoreDefaults);
    connect(defaultsButton, &QPushButton::clicked, this, &PreferencesDialog::loadDefaults);
    connect(m_pluginSelector, &KPluginWidget::changed, this, &PreferencesDialog::settingsChanged);
}

void PreferencesDialog::updateSettings()
{
    if (m_pluginSelector->isSaveNeeded()) {
        m_pluginSelector->save();
        Q_EMIT pluginsChanged();
    }
}

void PreferencesDialog::loadDefaults()
{
    m_pluginSelector->defaults();
}

void PreferencesDialog::settingsChanged()
{
    enableButton(QDialogButtonBox::Apply);
    enableButton(QDialogButtonBox::RestoreDefaults);
}

bool PreferencesDialog::isDefault()
{
    return KConfigDialog::isDefault() && m_pluginSelector->isDefault();
}

void PreferencesDialog::enableButton(QDialogButtonBox::StandardButton standardButton)
{
    QPushButton *button = buttonBox()->button(standardButton);
    if (button) {
        button->setEnabled(true);
    }
}
