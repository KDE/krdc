/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef VNCSETTINGSFORM_H
#define VNCSETTINGSFORM_H

#include "ui_vncpreferences.h"
#include "vncquality.h"

#include <QScopedValueRollback>

/**
 * Wires the fields of the VNC settings form so host settings and plugin defaults
 * share the same scaling and quality preset behavior.
 */
class VncSettingsForm
{
    Q_DISABLE_COPY_MOVE(VncSettingsForm)

public:
    VncSettingsForm() = default;

    Ui::VncPreferences ui;

    void setup(QWidget *parent)
    {
        ui.setupUi(parent);
        ui.kcfg_VncResizeDesktop->setVisible(SUPPORT_DESKTOP_RESIZE);

        QObject::connect(ui.kcfg_Quality, &QComboBox::currentIndexChanged, ui.kcfg_Quality, [this]() {
            if (!m_syncing) {
                syncQualityPreset();
            }
        });

        const auto onQualityKnobChanged = [this]() {
            if (m_syncing) {
                return;
            }
            if (ui.kcfg_Quality->currentIndex() != int(VncQualityPreset::Custom)) {
                const QScopedValueRollback<bool> guard(m_syncing, true);
                ui.kcfg_Quality->setCurrentIndex(int(VncQualityPreset::Custom));
            }
            updateQualityControls();
        };

        QObject::connect(ui.kcfg_VncCompressLevel, &QSlider::valueChanged, ui.kcfg_VncCompressLevel, onQualityKnobChanged);
        QObject::connect(ui.kcfg_VncEnableJpeg, &QCheckBox::toggled, ui.kcfg_VncEnableJpeg, onQualityKnobChanged);
        QObject::connect(ui.kcfg_VncJpegQuality, &QSlider::valueChanged, ui.kcfg_VncJpegQuality, onQualityKnobChanged);
        QObject::connect(ui.kcfg_VncColorDepth, &QComboBox::currentIndexChanged, ui.kcfg_VncColorDepth, [this]() {
            updateQualityControls();
        });

        updateQualityControls();
    }

    // Resizing the remote desktop turns on scaling too, for servers that do not allow it
    bool scalingEnabled() const
    {
        return !ui.originalSizeRadio->isChecked();
    }

    void setScaling(bool scale, bool resizeDesktop) const
    {
        if (resizeDesktop) {
            ui.kcfg_VncResizeDesktop->setChecked(true);
        } else if (scale) {
            ui.scaleToWindowRadio->setChecked(true);
        } else {
            ui.originalSizeRadio->setChecked(true);
        }
    }

    void syncQualityPreset()
    {
        const auto preset = static_cast<VncQualityPreset>(qBound(0, ui.kcfg_Quality->currentIndex(), int(VncQualityPreset::Custom)));
        if (preset != VncQualityPreset::Custom) {
            const QScopedValueRollback<bool> guard(m_syncing, true);
            const VncQualitySettings values = vncPresetSettings(preset);
            ui.kcfg_VncCompressLevel->setValue(values.compressLevel);
            ui.kcfg_VncEnableJpeg->setChecked(values.enableJpeg);
            ui.kcfg_VncJpegQuality->setValue(values.jpegQuality);
        }
        updateQualityControls();
    }

    template<typename Fn>
    void runWhileSyncing(Fn &&fn)
    {
        const QScopedValueRollback<bool> guard(m_syncing, true);
        fn();
    }

private:
    void updateQualityControls() const
    {
        ui.compressionValueLabel->setText(QString::number(ui.kcfg_VncCompressLevel->value()));
        ui.jpegQualityValueLabel->setText(QString::number(ui.kcfg_VncJpegQuality->value()));

        const auto preset = static_cast<VncQualityPreset>(qBound(0, ui.kcfg_Quality->currentIndex(), int(VncQualityPreset::Custom)));
        const auto depthSetting = static_cast<VncColorDepth>(qBound(0, ui.kcfg_VncColorDepth->currentIndex(), int(VncColorDepth::LowColor8)));
        const bool canJpeg = vncColorDepthSupportsJpeg(vncResolvedColorDepth(depthSetting, preset));

        ui.jpegLabel->setEnabled(canJpeg);
        ui.kcfg_VncEnableJpeg->setEnabled(canJpeg);
        const bool jpegQualityActive = canJpeg && ui.kcfg_VncEnableJpeg->isChecked();
        ui.jpegQualityLabel->setEnabled(jpegQualityActive);
        ui.jpegQualityField->setEnabled(jpegQualityActive);
    }

    bool m_syncing = false;
};

#endif
