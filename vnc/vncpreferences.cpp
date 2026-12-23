/*
    SPDX-FileCopyrightText: 2008 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "vncpreferences.h"
#include "settings.h"
#include "settingsform.h"
#include "vnchostsettings.h"

#include <KPluginFactory>

K_PLUGIN_CLASS(VncPreferences)

static bool defaultValue(const QString &setting)
{
    return Settings::self()->findItem(setting)->getDefault().toBool();
}

VncPreferences::VncPreferences(QObject *parent)
    : KCModule(parent)
{
    migrateVncDefaults();

    m_form.setup(widget());
    // An SSH tunnel is set up per host.
    m_form.ui.sshTunnelSection->hide();
    alignLabelColumns(widget());

    connect(m_form.ui.originalSizeRadio, &QRadioButton::toggled, this, &VncPreferences::updateScalingState);

    addConfig(Settings::self(), widget());
}

void VncPreferences::load()
{
    m_form.runWhileSyncing([this]() {
        KCModule::load();
        m_form.setScaling(Settings::scaling(), Settings::vncResizeDesktop());
        m_form.syncQualityPreset();
    });
    updateScalingState();
}

void VncPreferences::defaults()
{
    m_form.runWhileSyncing([this]() {
        KCModule::defaults();
        m_form.setScaling(defaultValue(QStringLiteral("Scaling")), defaultValue(QStringLiteral("VncResizeDesktop")));
        m_form.syncQualityPreset();
    });
    updateScalingState();
}

void VncPreferences::save()
{
    KCModule::save();
    Settings::setScaling(m_form.scalingEnabled());
    Settings::self()->save();
    updateScalingState();
}

void VncPreferences::updateScalingState()
{
    const bool scaling = m_form.scalingEnabled();
    unmanagedWidgetChangeState(scaling != Settings::scaling());
    unmanagedWidgetDefaultState(scaling == defaultValue(QStringLiteral("Scaling")));
}

#include "vncpreferences.moc"
