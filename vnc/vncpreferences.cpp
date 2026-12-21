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

static bool defaultScaling()
{
    return Settings::self()->findItem(QStringLiteral("Scaling"))->getDefault().toBool();
}

VncPreferences::VncPreferences(QObject *parent)
    : KCModule(parent)
{
    migrateVncDefaults();

    m_form.setup(widget());
    // An SSH tunnel is set up per host.
    m_form.ui.sshTunnelSection->hide();
    alignLabelColumns(widget());

    connect(m_form.ui.scaleToWindowRadio, &QRadioButton::toggled, this, &VncPreferences::updateScalingState);

    addConfig(Settings::self(), widget());
}

VncPreferences::~VncPreferences()
{
}

void VncPreferences::load()
{
    m_form.runWhileSyncing([this]() {
        KCModule::load();
        m_form.setScalingEnabled(Settings::scaling());
        m_form.syncQualityPreset();
    });
    updateScalingState();
}

void VncPreferences::defaults()
{
    m_form.runWhileSyncing([this]() {
        KCModule::defaults();
        m_form.setScalingEnabled(defaultScaling());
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
    unmanagedWidgetDefaultState(scaling == defaultScaling());
}

#include "vncpreferences.moc"
