/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef VNCSETTINGSFORM_H
#define VNCSETTINGSFORM_H

#include "settings.h"
#include "ui_vncpreferences.h"
#include "vncquality.h"

#include <KConfigGroup>

#include <QGuiApplication>
#include <QScopedValueRollback>
#include <QScreen>
#include <QSignalBlocker>
#include <QSize>
#include <QWindow>

#include <algorithm>
#include <array>

/**
 * Older versions only saved VNC/Quality without the compression and JPEG keys.
 * Keep the default group's values aligned with a saved preset once.
 */
inline void migrateVncDefaults()
{
    KConfigSkeleton *settings = Settings::self();
    KConfigGroup group = settings->config()->group(QStringLiteral("VNC"));
    if (group.readEntry("defaultsMigrated", false)) {
        return;
    }
    group.writeEntry("defaultsMigrated", true);
    const auto preset = static_cast<VncQualityPreset>(qBound(0, Settings::quality(), int(VncQualityPreset::Custom)));
    if (group.hasKey("Quality") && preset != VncQualityPreset::Custom && preset != VncQualityPreset::Medium) {
        const VncQualitySettings values = vncPresetSettings(preset);
        Settings::setVncCompressLevel(values.compressLevel);
        Settings::setVncEnableJpeg(values.enableJpeg);
        Settings::setVncJpegQuality(values.jpegQuality);
        for (const QString &name : {QStringLiteral("VncCompressLevel"), QStringLiteral("VncEnableJpeg"), QStringLiteral("VncJpegQuality")}) {
            settings->findItem(name)->writeConfig(settings->config());
        }
    }
    settings->config()->sync();
}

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

        QObject::connect(ui.scalingComboBox, &QComboBox::currentIndexChanged, ui.scalingComboBox, [this](int index) {
            QSize size;
            if (index > noneIndex && index < screenIndex) {
                size = presets[index - noneIndex - 1];
            } else if (index == screenIndex) {
                size = screenSize();
            }
            if (size.isValid()) {
                ui.kcfg_ScalingWidth->setValue(size.width());
                ui.kcfg_ScalingHeight->setValue(size.height());
            }
            updateScalingFields();
        });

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

    bool scalingEnabled() const
    {
        return ui.scalingComboBox->currentIndex() != noneIndex;
    }

    void selectScalingSize(bool enabled)
    {
        int index = noneIndex;
        if (enabled) {
            const QSize size(ui.kcfg_ScalingWidth->value(), ui.kcfg_ScalingHeight->value());
            const auto preset = std::find(presets.cbegin(), presets.cend(), size);
            if (preset != presets.cend()) {
                index = noneIndex + 1 + int(preset - presets.cbegin());
            } else if (const QSize screen = screenSize(); screen.isValid() && size == screen) {
                index = screenIndex;
            } else {
                index = customIndex;
            }
        }
        const QSignalBlocker blocker(ui.scalingComboBox);
        ui.scalingComboBox->setCurrentIndex(index);
        updateScalingFields();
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
    // The entries of scalingComboBox: no scaling, these sizes, the screen size, then a custom size.
    static constexpr int noneIndex = 0;
    static constexpr std::array<QSize, 3> presets = {QSize(1280, 720), QSize(1600, 900), QSize(1920, 1080)};
    static constexpr int screenIndex = noneIndex + 1 + int(presets.size());
    static constexpr int customIndex = screenIndex + 1;

    QSize screenSize() const
    {
        QWindow *window = ui.kcfg_ScalingWidth->window()->windowHandle();
        QScreen *screen = window ? window->screen() : qGuiApp->primaryScreen();
        return screen ? screen->size() * screen->devicePixelRatio() : QSize();
    }

    void updateScalingFields() const
    {
        ui.customSize->setVisible(ui.scalingComboBox->currentIndex() == customIndex);
    }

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
