/*
    SPDX-FileCopyrightText: 2007 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "vnchostsettings.h"

static constexpr char resize_desktop_config_key[] = "resizeDesktop";
static constexpr char quality_config_key[] = "quality";
static constexpr char color_depth_config_key[] = "colorDepth";
static constexpr char compress_level_config_key[] = "compressLevel";
static constexpr char enable_jpeg_config_key[] = "enableJpeg";
static constexpr char jpeg_quality_config_key[] = "jpegQuality";
static constexpr char dont_copy_passwords_config_key[] = "dont_copy_passwords";
static constexpr char scroll_multiplier_config_key[] = "scroll_multiplier";

static constexpr int scroll_multiplier_min = 1;
static constexpr int scroll_multiplier_max = 128;

VncHostSettings::VncHostSettings(const KConfigGroup &configGroup)
    : HostSettings(configGroup)
{
    migrateVncDefaults();
}

bool VncHostSettings::windowedScale() const
{
    return m_configGroup.readEntry("windowedScale", Settings::scaling());
}

bool VncHostSettings::showLocalCursor() const
{
    // Low quality mostly means a slow connection, where the remote cursor lags behind
    return HostSettings::showLocalCursor() || qualityPreset() == VncQualityPreset::Low;
}

void VncHostSettings::setWindowedScale(bool scale)
{
    // Or resizeDesktop() would no longer follow the default after a zoom
    setResizeDesktop(resizeDesktop());
    HostSettings::setWindowedScale(scale);
}

bool VncHostSettings::resizeDesktop() const
{
    // Hosts saved before this setting existed keep their scaling choice
    const bool defaultValue = !m_configGroup.hasKey("windowedScale") && Settings::vncResizeDesktop();
    return m_configGroup.readEntry(resize_desktop_config_key, defaultValue);
}

void VncHostSettings::setResizeDesktop(bool resize)
{
    m_configGroup.writeEntry(resize_desktop_config_key, resize);
}

void VncHostSettings::setQualityPreset(VncQualityPreset preset)
{
    const int index = qBound(0, int(preset), int(VncQualityPreset::Custom));
    // Stored 1-based so existing configs keep their meaning (High=1, Medium=2, Low=3).
    m_configGroup.writeEntry(quality_config_key, index + 1);
}

VncQualityPreset VncHostSettings::qualityPreset() const
{
    const int stored = m_configGroup.readEntry(quality_config_key, Settings::quality() + 1);
    if (stored < 1 || stored > int(VncQualityPreset::Custom) + 1) {
        return VncQualityPreset::Medium;
    }
    return static_cast<VncQualityPreset>(stored - 1);
}

void VncHostSettings::setColorDepth(VncColorDepth value)
{
    m_configGroup.writeEntry(color_depth_config_key, qBound(0, int(value), int(VncColorDepth::LowColor8)));
}

VncColorDepth VncHostSettings::colorDepth() const
{
    const int stored = m_configGroup.readEntry(color_depth_config_key, Settings::vncColorDepth());
    return static_cast<VncColorDepth>(qBound(0, stored, int(VncColorDepth::LowColor8)));
}

VncColorDepth VncHostSettings::resolvedColorDepth() const
{
    return vncResolvedColorDepth(colorDepth(), qualityPreset());
}

void VncHostSettings::setCompressLevel(int level)
{
    m_configGroup.writeEntry(compress_level_config_key, qBound(vncMinQualityLevel, level, vncMaxQualityLevel));
}

int VncHostSettings::compressLevel() const
{
    return qBound(vncMinQualityLevel, m_configGroup.readEntry(compress_level_config_key, Settings::vncCompressLevel()), vncMaxQualityLevel);
}

void VncHostSettings::setEnableJpeg(bool enable)
{
    m_configGroup.writeEntry(enable_jpeg_config_key, enable);
}

bool VncHostSettings::enableJpeg() const
{
    return m_configGroup.readEntry(enable_jpeg_config_key, Settings::vncEnableJpeg());
}

void VncHostSettings::setJpegQuality(int quality)
{
    m_configGroup.writeEntry(jpeg_quality_config_key, qBound(vncMinQualityLevel, quality, vncMaxQualityLevel));
}

int VncHostSettings::jpegQuality() const
{
    return qBound(vncMinQualityLevel, m_configGroup.readEntry(jpeg_quality_config_key, Settings::vncJpegQuality()), vncMaxQualityLevel);
}

VncQualitySettings VncHostSettings::effectiveQualitySettings() const
{
    const VncQualityPreset preset = qualityPreset();
    if (preset != VncQualityPreset::Custom) {
        return vncPresetSettings(preset);
    }
    return {compressLevel(), enableJpeg(), jpegQuality()};
}

bool VncHostSettings::dontCopyPasswords() const
{
    return m_configGroup.readEntry(dont_copy_passwords_config_key, Settings::dontCopyPasswords());
}

void VncHostSettings::setDontCopyPasswords(bool value)
{
    m_configGroup.writeEntry(dont_copy_passwords_config_key, value);
}

int VncHostSettings::scrollMultiplier() const
{
    const int multiplier = m_configGroup.readEntry(scroll_multiplier_config_key, Settings::scrollMultiplier());
    return qBound(scroll_multiplier_min, multiplier, scroll_multiplier_max);
}

void VncHostSettings::setScrollMultiplier(int multiplier)
{
    m_configGroup.writeEntry(scroll_multiplier_config_key, qBound(scroll_multiplier_min, multiplier, scroll_multiplier_max));
}
