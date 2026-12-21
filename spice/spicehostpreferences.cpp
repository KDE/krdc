/*
    SPDX-FileCopyrightText: 2024 KRDC Contributors

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "spicehostpreferences.h"
#include "settings.h"
#include "spicesettingsform.h"

#include <spice/enums.h>

static const char enable_audio_config_key[] = "enableAudio";
static const char enable_microphone_config_key[] = "enableMicrophone";
static const char resolution_config_key[] = "resolution";
static const char image_compression_config_key[] = "imageCompression";

SpiceHostPreferences::SpiceHostPreferences(KConfigGroup configGroup, QObject *parent)
    : HostPreferences(configGroup, parent)
{
}

SpiceHostPreferences::~SpiceHostPreferences()
{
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

    applySpiceResolutionToForm(spiceUi, resolution());
    spiceUi.kcfg_SpiceWidth->setValue(width());
    spiceUi.kcfg_SpiceHeight->setValue(height());
    spiceUi.kcfg_SpiceScaleToWindow->setChecked(windowedScale());
    spiceUi.kcfg_SpiceEnableAudio->setChecked(enableAudio());
    spiceUi.kcfg_SpiceEnableMicrophone->setChecked(enableMicrophone());
    spiceUi.kcfg_SpiceImageCompression->setCurrentIndex(imageCompression());

    setupSpiceSettingsForm(spiceUi);
    addLiveSetting(spiceUi.resolutionField);

    return spicePage;
}

void SpiceHostPreferences::acceptConfig()
{
    HostPreferences::acceptConfig();
    setResolution(spiceResolutionFromForm(spiceUi));
    setWidth(spiceUi.kcfg_SpiceWidth->value());
    setHeight(spiceUi.kcfg_SpiceHeight->value());
    setWindowedScale(spiceUi.kcfg_SpiceScaleToWindow->isChecked());
    setEnableAudio(spiceUi.kcfg_SpiceEnableAudio->isChecked());
    setEnableMicrophone(spiceUi.kcfg_SpiceEnableMicrophone->isChecked());
    setImageCompression(spiceUi.kcfg_SpiceImageCompression->currentIndex());
}

bool SpiceHostPreferences::windowedScale() const
{
    return m_configGroup.readEntry("windowedScale", Settings::spiceScaleToWindow());
}

int SpiceHostPreferences::width() const
{
    return m_configGroup.readEntry("width", Settings::spiceWidth());
}

int SpiceHostPreferences::height() const
{
    return m_configGroup.readEntry("height", Settings::spiceHeight());
}

bool SpiceHostPreferences::enableAudio() const
{
    return m_configGroup.readEntry(enable_audio_config_key, Settings::spiceEnableAudio());
}

void SpiceHostPreferences::setEnableAudio(bool enable)
{
    m_configGroup.writeEntry(enable_audio_config_key, enable);
}

bool SpiceHostPreferences::enableMicrophone() const
{
    return m_configGroup.readEntry(enable_microphone_config_key, Settings::spiceEnableMicrophone());
}

void SpiceHostPreferences::setEnableMicrophone(bool enable)
{
    m_configGroup.writeEntry(enable_microphone_config_key, enable);
}

SpiceHostPreferences::Resolution SpiceHostPreferences::resolution() const
{
    const int stored = m_configGroup.readEntry(resolution_config_key, Settings::spiceResolution());
    return Resolution(qBound(0, stored, int(Resolution::FixedWindow)));
}

void SpiceHostPreferences::setResolution(Resolution res)
{
    m_configGroup.writeEntry(resolution_config_key, int(res));
}

int SpiceHostPreferences::imageCompression() const
{
    return qBound(0, m_configGroup.readEntry(image_compression_config_key, Settings::spiceImageCompression()), SPICE_IMAGE_COMPRESSION_ENUM_END - 1);
}

void SpiceHostPreferences::setImageCompression(int compression)
{
    m_configGroup.writeEntry(image_compression_config_key, compression);
}
