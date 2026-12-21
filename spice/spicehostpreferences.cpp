/*
    SPDX-FileCopyrightText: 2024 KRDC Contributors

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "spicehostpreferences.h"
#include "spicesettingsform.h"

SpiceHostPreferences::SpiceHostPreferences(KConfigGroup configGroup, QObject *parent)
    : HostPreferences(parent)
    , m_settings(configGroup)
{
}

SpiceHostPreferences::~SpiceHostPreferences()
{
}

HostSettings &SpiceHostPreferences::settings()
{
    return m_settings;
}

QWidget *SpiceHostPreferences::createProtocolSpecificConfigPage(QWidget *sshTunnelWidget)
{
    QWidget *spicePage = new QWidget();
    spiceUi.setupUi(spicePage);
    if (sshTunnelWidget) {
        spiceUi.sshTunnelLayout->addWidget(sshTunnelWidget);
    } else {
        spiceUi.sshTunnelSection->hide();
    }

    applySpiceResolutionToForm(spiceUi, m_settings.resolution());
    spiceUi.kcfg_SpiceWidth->setValue(m_settings.width());
    spiceUi.kcfg_SpiceHeight->setValue(m_settings.height());
    spiceUi.kcfg_SpiceScaleToWindow->setChecked(m_settings.windowedScale());
    spiceUi.kcfg_SpiceEnableAudio->setChecked(m_settings.enableAudio());
    spiceUi.kcfg_SpiceEnableMicrophone->setChecked(m_settings.enableMicrophone());
    spiceUi.kcfg_SpiceImageCompression->setCurrentIndex(m_settings.imageCompression());

    setupSpiceSettingsForm(spiceUi);
    addLiveSetting(spiceUi.resolutionField);

    return spicePage;
}

void SpiceHostPreferences::acceptConfig()
{
    HostPreferences::acceptConfig();
    m_settings.setResolution(spiceResolutionFromForm(spiceUi));
    m_settings.setWidth(spiceUi.kcfg_SpiceWidth->value());
    m_settings.setHeight(spiceUi.kcfg_SpiceHeight->value());
    m_settings.setWindowedScale(spiceUi.kcfg_SpiceScaleToWindow->isChecked());
    m_settings.setEnableAudio(spiceUi.kcfg_SpiceEnableAudio->isChecked());
    m_settings.setEnableMicrophone(spiceUi.kcfg_SpiceEnableMicrophone->isChecked());
    m_settings.setImageCompression(spiceUi.kcfg_SpiceImageCompression->currentIndex());
}
