/*
    SPDX-FileCopyrightText: 2007 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "vnchostpreferences.h"
#include "settings.h"

static constexpr char quality_config_key[] = "quality";
static constexpr char color_depth_config_key[] = "colorDepth";
static constexpr char compress_level_config_key[] = "compressLevel";
static constexpr char enable_jpeg_config_key[] = "enableJpeg";
static constexpr char jpeg_quality_config_key[] = "jpegQuality";
static constexpr char dont_copy_passwords_config_key[] = "dont_copy_passwords";
static constexpr char scroll_multiplier_config_key[] = "scroll_multiplier";

static constexpr int scroll_multiplier_min = 1;
static constexpr int scroll_multiplier_max = 128;

VncHostPreferences::VncHostPreferences(KConfigGroup configGroup, QObject *parent)
    : HostPreferences(configGroup, parent)
{
    migrateVncDefaults();
}

VncHostPreferences::~VncHostPreferences()
{
}

bool VncHostPreferences::windowedScale()
{
    return m_configGroup.readEntry("windowedScale", Settings::scaling());
}

int VncHostPreferences::width()
{
    return m_configGroup.readEntry("width", Settings::scalingWidth());
}

int VncHostPreferences::height()
{
    return m_configGroup.readEntry("height", Settings::scalingHeight());
}

QWidget *VncHostPreferences::createProtocolSpecificConfigPage(QWidget *sshTunnelWidget)
{
    auto *vncPage = new QWidget();
    m_form.setup(vncPage);
    if (sshTunnelWidget) {
        m_form.ui.sshTunnelLayout->addWidget(sshTunnelWidget);
    } else {
        m_form.ui.sshTunnelSection->hide();
    }

    m_form.runWhileSyncing([this]() {
        const VncQualitySettings qualitySettings = effectiveQualitySettings();
        m_form.ui.kcfg_ScalingWidth->setValue(width());
        m_form.ui.kcfg_ScalingHeight->setValue(height());
        m_form.ui.kcfg_VncColorDepth->setCurrentIndex(int(colorDepth()));
        m_form.ui.kcfg_ScrollMultiplier->setValue(scrollMultiplier());
        m_form.ui.kcfg_DontCopyPasswords->setChecked(dontCopyPasswords());
        m_form.ui.kcfg_Quality->setCurrentIndex(int(qualityPreset()));
        m_form.ui.kcfg_VncCompressLevel->setValue(qualitySettings.compressLevel);
        m_form.ui.kcfg_VncEnableJpeg->setChecked(qualitySettings.enableJpeg);
        m_form.ui.kcfg_VncJpegQuality->setValue(qualitySettings.jpegQuality);
        m_form.selectScalingSize(windowedScale());
        m_form.syncQualityPreset();
    });

    const VncColorDepth initialColorDepth = resolvedColorDepth();
    const auto colorDepthUnchanged = [this, initialColorDepth]() {
        const auto depth = static_cast<VncColorDepth>(qBound(0, m_form.ui.kcfg_VncColorDepth->currentIndex(), int(VncColorDepth::LowColor8)));
        const auto preset = static_cast<VncQualityPreset>(qBound(0, m_form.ui.kcfg_Quality->currentIndex(), int(VncQualityPreset::Custom)));
        return vncResolvedColorDepth(depth, preset) == initialColorDepth;
    };
    addLiveSetting(m_form.ui.scalingField);
    addLiveSetting(m_form.ui.kcfg_ScrollMultiplier);
    addLiveSetting(m_form.ui.kcfg_DontCopyPasswords);
    addLiveSetting(m_form.ui.kcfg_VncCompressLevel);
    addLiveSetting(m_form.ui.kcfg_VncEnableJpeg);
    addLiveSetting(m_form.ui.kcfg_VncJpegQuality);
    addLiveSetting(m_form.ui.kcfg_Quality, colorDepthUnchanged);
    addLiveSetting(m_form.ui.kcfg_VncColorDepth, colorDepthUnchanged);

    return vncPage;
}

void VncHostPreferences::acceptConfig()
{
    HostPreferences::acceptConfig();

    const bool scaling = m_form.scalingEnabled();
    setWindowedScale(scaling);
    if (scaling) {
        setWidth(m_form.ui.kcfg_ScalingWidth->value());
        setHeight(m_form.ui.kcfg_ScalingHeight->value());
    }
    setColorDepth(static_cast<VncColorDepth>(m_form.ui.kcfg_VncColorDepth->currentIndex()));
    setScrollMultiplier(m_form.ui.kcfg_ScrollMultiplier->value());
    setDontCopyPasswords(m_form.ui.kcfg_DontCopyPasswords->isChecked());
    setQualityPreset(static_cast<VncQualityPreset>(m_form.ui.kcfg_Quality->currentIndex()));
    setCompressLevel(m_form.ui.kcfg_VncCompressLevel->value());
    setEnableJpeg(m_form.ui.kcfg_VncEnableJpeg->isChecked());
    setJpegQuality(m_form.ui.kcfg_VncJpegQuality->value());
}

void VncHostPreferences::setQualityPreset(VncQualityPreset preset)
{
    const int index = qBound(0, int(preset), int(VncQualityPreset::Custom));
    // Stored 1-based for compatibility with legacy RemoteView::Quality values (High=1, Medium=2, Low=3).
    m_configGroup.writeEntry(quality_config_key, index + 1);
}

VncQualityPreset VncHostPreferences::qualityPreset() const
{
    const int stored = m_configGroup.readEntry(quality_config_key, Settings::quality() + 1);
    if (stored < 1 || stored > int(VncQualityPreset::Custom) + 1) {
        return VncQualityPreset::Medium;
    }
    return static_cast<VncQualityPreset>(stored - 1);
}

void VncHostPreferences::setColorDepth(VncColorDepth colorDepth)
{
    m_configGroup.writeEntry(color_depth_config_key, qBound(0, int(colorDepth), int(VncColorDepth::LowColor8)));
}

VncColorDepth VncHostPreferences::colorDepth() const
{
    const int stored = m_configGroup.readEntry(color_depth_config_key, Settings::vncColorDepth());
    return static_cast<VncColorDepth>(qBound(0, stored, int(VncColorDepth::LowColor8)));
}

VncColorDepth VncHostPreferences::resolvedColorDepth() const
{
    return vncResolvedColorDepth(colorDepth(), qualityPreset());
}

void VncHostPreferences::setCompressLevel(int level)
{
    m_configGroup.writeEntry(compress_level_config_key, qBound(vncMinQualityLevel, level, vncMaxQualityLevel));
}

int VncHostPreferences::compressLevel() const
{
    return qBound(vncMinQualityLevel, m_configGroup.readEntry(compress_level_config_key, Settings::vncCompressLevel()), vncMaxQualityLevel);
}

void VncHostPreferences::setEnableJpeg(bool enable)
{
    m_configGroup.writeEntry(enable_jpeg_config_key, enable);
}

bool VncHostPreferences::enableJpeg() const
{
    return m_configGroup.readEntry(enable_jpeg_config_key, Settings::vncEnableJpeg());
}

void VncHostPreferences::setJpegQuality(int quality)
{
    m_configGroup.writeEntry(jpeg_quality_config_key, qBound(vncMinQualityLevel, quality, vncMaxQualityLevel));
}

int VncHostPreferences::jpegQuality() const
{
    return qBound(vncMinQualityLevel, m_configGroup.readEntry(jpeg_quality_config_key, Settings::vncJpegQuality()), vncMaxQualityLevel);
}

VncQualitySettings VncHostPreferences::effectiveQualitySettings() const
{
    const VncQualityPreset preset = qualityPreset();
    if (preset != VncQualityPreset::Custom) {
        return vncPresetSettings(preset);
    }
    return {compressLevel(), enableJpeg(), jpegQuality()};
}

bool VncHostPreferences::dontCopyPasswords() const
{
    return m_configGroup.readEntry(dont_copy_passwords_config_key, Settings::dontCopyPasswords());
}

void VncHostPreferences::setDontCopyPasswords(bool dontCopyPasswords)
{
    m_configGroup.writeEntry(dont_copy_passwords_config_key, dontCopyPasswords);
}

int VncHostPreferences::scrollMultiplier() const
{
    const int multiplier = m_configGroup.readEntry(scroll_multiplier_config_key, Settings::scrollMultiplier());
    return qBound(scroll_multiplier_min, multiplier, scroll_multiplier_max);
}

void VncHostPreferences::setScrollMultiplier(int multiplier)
{
    m_configGroup.writeEntry(scroll_multiplier_config_key, qBound(scroll_multiplier_min, multiplier, scroll_multiplier_max));
}
