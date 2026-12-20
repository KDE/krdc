/*
    SPDX-FileCopyrightText: 2024 KRDC Contributors

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "spicepreferences.h"

#include "settings.h"
#include "settingsform.h"
#include "spicesettingsform.h"

#include <KPluginFactory>

K_PLUGIN_CLASS(SpicePreferences)

static int defaultResolution()
{
    return Settings::self()->findItem(QStringLiteral("SpiceResolution"))->getDefault().toInt();
}

SpicePreferences::SpicePreferences(QObject *parent)
    : KCModule(parent)
{
    m_ui.setupUi(widget());
    // An SSH tunnel is set up per host.
    m_ui.sshTunnelSection->hide();
    setupSpiceSettingsForm(m_ui);
    alignLabelColumns(widget());

    // The radio layout differs from the stored value, so it is not managed by addConfig().
    connect(m_ui.dynamicResolutionRadio, &QRadioButton::toggled, this, &SpicePreferences::updateResolutionState);
    connect(m_ui.fixedResolutionCombo, &QComboBox::currentIndexChanged, this, &SpicePreferences::updateResolutionState);

    addConfig(Settings::self(), widget());
}

SpicePreferences::~SpicePreferences()
{
}

void SpicePreferences::load()
{
    KCModule::load();
    applySpiceResolutionToForm(m_ui, SpiceHostPreferences::Resolution(Settings::spiceResolution()));
    updateResolutionState();
}

void SpicePreferences::save()
{
    KCModule::save();
    Settings::setSpiceResolution(int(spiceResolutionFromForm(m_ui)));
    Settings::self()->save();
    updateResolutionState();
}

void SpicePreferences::defaults()
{
    KCModule::defaults();
    applySpiceResolutionToForm(m_ui, SpiceHostPreferences::Resolution(defaultResolution()));
    updateResolutionState();
}

void SpicePreferences::updateResolutionState()
{
    const int resolution = int(spiceResolutionFromForm(m_ui));
    unmanagedWidgetChangeState(resolution != Settings::spiceResolution());
    unmanagedWidgetDefaultState(resolution == defaultResolution());
}

#include "spicepreferences.moc"
