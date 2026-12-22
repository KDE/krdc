/*
    SPDX-FileCopyrightText: 2024 KRDC Contributors

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "spicehostsettings.h"
#include "settings.h"

#include <spice/enums.h>

static constexpr char enable_audio_config_key[] = "enableAudio";
static constexpr char enable_microphone_config_key[] = "enableMicrophone";
static constexpr char resolution_config_key[] = "resolution";
static constexpr char image_compression_config_key[] = "imageCompression";

SpiceHostSettings::SpiceHostSettings(const KConfigGroup &configGroup)
    : HostSettings(configGroup)
{
}

bool SpiceHostSettings::windowedScale() const
{
    return m_configGroup.readEntry("windowedScale", Settings::spiceScaleToWindow());
}

int SpiceHostSettings::width() const
{
    return m_configGroup.readEntry("width", Settings::spiceWidth());
}

int SpiceHostSettings::height() const
{
    return m_configGroup.readEntry("height", Settings::spiceHeight());
}

bool SpiceHostSettings::enableAudio() const
{
    return m_configGroup.readEntry(enable_audio_config_key, Settings::spiceEnableAudio());
}

void SpiceHostSettings::setEnableAudio(bool enable)
{
    m_configGroup.writeEntry(enable_audio_config_key, enable);
}

bool SpiceHostSettings::enableMicrophone() const
{
    return m_configGroup.readEntry(enable_microphone_config_key, Settings::spiceEnableMicrophone());
}

void SpiceHostSettings::setEnableMicrophone(bool enable)
{
    m_configGroup.writeEntry(enable_microphone_config_key, enable);
}

SpiceHostSettings::Resolution SpiceHostSettings::resolution() const
{
    const int stored = m_configGroup.readEntry(resolution_config_key, Settings::spiceResolution());
    return Resolution(qBound(0, stored, int(Resolution::FixedWindow)));
}

void SpiceHostSettings::setResolution(Resolution res)
{
    m_configGroup.writeEntry(resolution_config_key, int(res));
}

int SpiceHostSettings::imageCompression() const
{
    return qBound(0, m_configGroup.readEntry(image_compression_config_key, Settings::spiceImageCompression()), SPICE_IMAGE_COMPRESSION_ENUM_END - 1);
}

void SpiceHostSettings::setImageCompression(int compression)
{
    m_configGroup.writeEntry(image_compression_config_key, compression);
}
