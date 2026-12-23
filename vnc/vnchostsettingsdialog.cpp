/*
    SPDX-FileCopyrightText: 2007 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "vnchostsettingsdialog.h"

VncHostSettingsDialog::VncHostSettingsDialog(const KConfigGroup &configGroup, QObject *parent)
    : HostSettingsDialog(parent)
    , m_settings(configGroup)
{
}

HostSettings &VncHostSettingsDialog::settings()
{
    return m_settings;
}

QWidget *VncHostSettingsDialog::createProtocolSpecificConfigPage(QWidget *sshTunnelWidget)
{
    auto *vncPage = new QWidget();
    m_form.setup(vncPage);
    if (sshTunnelWidget) {
        m_form.ui.sshTunnelLayout->addWidget(sshTunnelWidget);
    } else {
        m_form.ui.sshTunnelSection->hide();
    }

    m_form.runWhileSyncing([this]() {
        const VncQualitySettings qualitySettings = m_settings.effectiveQualitySettings();
        m_form.ui.kcfg_VncColorDepth->setCurrentIndex(int(m_settings.colorDepth()));
        m_form.ui.kcfg_ScrollMultiplier->setValue(m_settings.scrollMultiplier());
        m_form.ui.kcfg_DontCopyPasswords->setChecked(m_settings.dontCopyPasswords());
        m_form.ui.kcfg_Quality->setCurrentIndex(int(m_settings.qualityPreset()));
        m_form.ui.kcfg_VncCompressLevel->setValue(qualitySettings.compressLevel);
        m_form.ui.kcfg_VncEnableJpeg->setChecked(qualitySettings.enableJpeg);
        m_form.ui.kcfg_VncJpegQuality->setValue(qualitySettings.jpegQuality);
        m_form.setScaling(m_settings.windowedScale(), m_settings.resizeDesktop());
        m_form.syncQualityPreset();
    });

    const VncColorDepth initialColorDepth = m_settings.resolvedColorDepth();
    const auto colorDepthUnchanged = [this, initialColorDepth]() {
        const auto depth = static_cast<VncColorDepth>(qBound(0, m_form.ui.kcfg_VncColorDepth->currentIndex(), int(VncColorDepth::LowColor8)));
        const auto preset = static_cast<VncQualityPreset>(qBound(0, m_form.ui.kcfg_Quality->currentIndex(), int(VncQualityPreset::Custom)));
        return vncResolvedColorDepth(depth, preset) == initialColorDepth;
    };
    addLiveSetting(m_form.ui.originalSizeRadio);
    addLiveSetting(m_form.ui.scaleToWindowRadio);
    addLiveSetting(m_form.ui.kcfg_VncResizeDesktop);
    addLiveSetting(m_form.ui.kcfg_ScrollMultiplier);
    addLiveSetting(m_form.ui.kcfg_DontCopyPasswords);
    addLiveSetting(m_form.ui.kcfg_VncCompressLevel);
    addLiveSetting(m_form.ui.kcfg_VncEnableJpeg);
    addLiveSetting(m_form.ui.kcfg_VncJpegQuality);
    addLiveSetting(m_form.ui.kcfg_Quality, colorDepthUnchanged);
    addLiveSetting(m_form.ui.kcfg_VncColorDepth, colorDepthUnchanged);

    return vncPage;
}

void VncHostSettingsDialog::acceptConfig()
{
    HostSettingsDialog::acceptConfig();

    const bool resizeDesktop = m_form.ui.kcfg_VncResizeDesktop->isChecked();
    // The zoom may have turned scaling off since resizing was chosen
    if (!resizeDesktop || !m_settings.resizeDesktop()) {
        m_settings.setWindowedScale(m_form.scalingEnabled());
    }
    m_settings.setResizeDesktop(resizeDesktop);
    m_settings.setColorDepth(static_cast<VncColorDepth>(m_form.ui.kcfg_VncColorDepth->currentIndex()));
    m_settings.setScrollMultiplier(m_form.ui.kcfg_ScrollMultiplier->value());
    m_settings.setDontCopyPasswords(m_form.ui.kcfg_DontCopyPasswords->isChecked());
    m_settings.setQualityPreset(static_cast<VncQualityPreset>(m_form.ui.kcfg_Quality->currentIndex()));
    m_settings.setCompressLevel(m_form.ui.kcfg_VncCompressLevel->value());
    m_settings.setEnableJpeg(m_form.ui.kcfg_VncEnableJpeg->isChecked());
    m_settings.setJpegQuality(m_form.ui.kcfg_VncJpegQuality->value());
}
