/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef RDPSETTINGSFORM_H
#define RDPSETTINGSFORM_H

#include "rdphostsettings.h"
#include "settingsform.h"
#include "ui_rdppreferences.h"

#include <QStyle>

#include <algorithm>
#include <array>

inline constexpr std::array<RdpHostSettings::Resolution, 6> fixedResolutionItems = {
    RdpHostSettings::Resolution::Small,
    RdpHostSettings::Resolution::Medium,
    RdpHostSettings::Resolution::Large,
    RdpHostSettings::Resolution::FixedWindow,
    RdpHostSettings::Resolution::MatchScreen,
    RdpHostSettings::Resolution::Custom,
};
inline constexpr int defaultFixedResolutionIndex = 3;
static_assert(fixedResolutionItems[defaultFixedResolutionIndex] == RdpHostSettings::Resolution::FixedWindow);

inline void applyResolutionToForm(const Ui::RdpPreferences &ui, RdpHostSettings::Resolution resolution)
{
    switch (resolution) {
    case RdpHostSettings::Resolution::MatchWindow:
        ui.dynamicResolutionRadio->setChecked(true);
        break;
    case RdpHostSettings::Resolution::AllScreens:
        ui.allScreensRadio->setChecked(true);
        break;
    default: {
        ui.fixedResolutionRadio->setChecked(true);
        const auto it = std::find(fixedResolutionItems.cbegin(), fixedResolutionItems.cend(), resolution);
        const int index = it != fixedResolutionItems.cend() ? int(it - fixedResolutionItems.cbegin()) : defaultFixedResolutionIndex;
        ui.fixedResolutionCombo->setCurrentIndex(index);
        break;
    }
    }
}

inline RdpHostSettings::Resolution resolutionFromForm(const Ui::RdpPreferences &ui)
{
    if (ui.dynamicResolutionRadio->isChecked()) {
        return RdpHostSettings::Resolution::MatchWindow;
    }
    if (ui.allScreensRadio->isChecked()) {
        return RdpHostSettings::Resolution::AllScreens;
    }
    const int index = qBound(0, ui.fixedResolutionCombo->currentIndex(), int(fixedResolutionItems.size()) - 1);
    return fixedResolutionItems.at(index);
}

/**
 * Makes the fields of the RDP settings form follow each other, the same way for the
 * settings of a host and for the default settings.
 */
inline void setupRdpSettingsForm(const Ui::RdpPreferences &ui)
{
    if (QStyle *style = ui.fixedResolutionRadio->style()) {
        const int indent = style->pixelMetric(QStyle::PM_ExclusiveIndicatorWidth, nullptr, ui.fixedResolutionRadio)
            + style->pixelMetric(QStyle::PM_RadioButtonLabelSpacing, nullptr, ui.fixedResolutionRadio);
        ui.fixedResolutionOptionsLayout->setContentsMargins(indent, 0, 0, 0);
    }

    const auto updateDisplayMode = [ui]() {
        const bool isFixed = ui.fixedResolutionRadio->isChecked();
        ui.fixedResolutionOptions->setVisible(isFixed);
        ui.customResolution->setVisible(resolutionFromForm(ui) == RdpHostSettings::Resolution::Custom);
        if (isFixed) {
            if (QWidget *dialog = ui.fixedResolutionOptions->window(); dialog && dialog->isVisible()) {
                if (QLayout *layout = dialog->layout()) {
                    layout->activate();
                }
                const QSize needed = dialog->size().expandedTo(dialog->sizeHint());
                if (needed != dialog->size()) {
                    dialog->resize(needed);
                }
            }
        }
    };
    updateDisplayMode();
    QObject::connect(ui.fixedResolutionRadio, &QRadioButton::toggled, ui.fixedResolutionOptions, updateDisplayMode);
    QObject::connect(ui.fixedResolutionCombo, &QComboBox::currentIndexChanged, ui.fixedResolutionOptions, updateDisplayMode);

    QWidget *customScaleFactor = ui.kcfg_DesktopScaleFactorCustom;
    const auto updateScaleFactor = [customScaleFactor](int index) {
        customScaleFactor->setVisible(index == int(RdpHostSettings::DesktopScaleFactor::Custom));
    };
    updateScaleFactor(ui.kcfg_DesktopScaleFactor->currentIndex());
    QObject::connect(ui.kcfg_DesktopScaleFactor, &QComboBox::currentIndexChanged, customScaleFactor, updateScaleFactor);

    QWidget *customCursorScaleFactor = ui.kcfg_CursorScaleFactorCustom;
    const auto updateCursorScaleFactor = [customCursorScaleFactor](int index) {
        customCursorScaleFactor->setVisible(index == int(RdpHostSettings::CursorScaleFactor::Custom));
    };
    updateCursorScaleFactor(ui.kcfg_CursorScaleFactor->currentIndex());
    QObject::connect(ui.kcfg_CursorScaleFactor, &QComboBox::currentIndexChanged, customCursorScaleFactor, updateCursorScaleFactor);

    // The accelerated graphics modes only work with 32-bit color.
    QComboBox *colorDepth = ui.kcfg_ColorDepth;
    const auto updateColorDepth = [colorDepth](int index) {
        const bool selectable = index == int(RdpHostSettings::Acceleration::Disabled);
        colorDepth->setEnabled(selectable);
        if (!selectable) {
            colorDepth->setCurrentIndex(0);
        }
    };
    updateColorDepth(ui.kcfg_Acceleration->currentIndex());
    QObject::connect(ui.kcfg_Acceleration, &QComboBox::currentIndexChanged, colorDepth, updateColorDepth);

    showRowsWhileChecked(ui.connectionLayout,
                         ui.kcfg_UseGateway,
                         {ui.kcfg_GatewayServer, ui.kcfg_GatewayUsername, ui.kcfg_GatewayPassword, ui.kcfg_GatewayDomain, ui.kcfg_GatewayTransportType});
    showRowsWhileChecked(ui.connectionLayout, ui.kcfg_UseProxy, {ui.kcfg_ProxyHost, ui.kcfg_ProxyUsername, ui.kcfg_ProxyPassword, ui.kcfg_ProxyProtocol});

    // Without a security protocol, the connection cannot be negotiated, so the last one stays checked.
    const QList<QCheckBox *> protocols = {ui.kcfg_SecurityNLA, ui.kcfg_SecurityTLS, ui.kcfg_SecurityRDP, ui.kcfg_SecurityEXT};
    const auto keepOneProtocol = [protocols]() {
        const auto checked = std::count_if(protocols.cbegin(), protocols.cend(), [](QCheckBox *protocol) {
            return protocol->isChecked();
        });
        for (QCheckBox *protocol : protocols) {
            protocol->setEnabled(checked > 1 || !protocol->isChecked());
        }
    };
    keepOneProtocol();
    for (QCheckBox *protocol : protocols) {
        QObject::connect(protocol, &QCheckBox::toggled, protocol, keepOneProtocol);
    }
}

#endif
