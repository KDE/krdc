/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef SPICESETTINGSFORM_H
#define SPICESETTINGSFORM_H

#include "spicehostpreferences.h"
#include "ui_spicepreferences.h"

#include <QStyle>

#include <algorithm>
#include <array>

inline constexpr std::array<SpiceHostPreferences::Resolution, 6> spiceFixedResolutionItems = {
    SpiceHostPreferences::Resolution::Small,
    SpiceHostPreferences::Resolution::Medium,
    SpiceHostPreferences::Resolution::Large,
    SpiceHostPreferences::Resolution::FixedWindow,
    SpiceHostPreferences::Resolution::MatchScreen,
    SpiceHostPreferences::Resolution::Custom,
};
inline constexpr int spiceDefaultFixedResolutionIndex = 3;
static_assert(spiceFixedResolutionItems[spiceDefaultFixedResolutionIndex] == SpiceHostPreferences::Resolution::FixedWindow);

inline void applySpiceResolutionToForm(const Ui::SpicePreferences &ui, SpiceHostPreferences::Resolution resolution)
{
    if (resolution == SpiceHostPreferences::Resolution::MatchWindow) {
        ui.dynamicResolutionRadio->setChecked(true);
        return;
    }
    ui.fixedResolutionRadio->setChecked(true);
    const auto it = std::find(spiceFixedResolutionItems.cbegin(), spiceFixedResolutionItems.cend(), resolution);
    const int index = it != spiceFixedResolutionItems.cend() ? int(it - spiceFixedResolutionItems.cbegin()) : spiceDefaultFixedResolutionIndex;
    ui.fixedResolutionCombo->setCurrentIndex(index);
}

inline SpiceHostPreferences::Resolution spiceResolutionFromForm(const Ui::SpicePreferences &ui)
{
    if (ui.dynamicResolutionRadio->isChecked()) {
        return SpiceHostPreferences::Resolution::MatchWindow;
    }
    const int index = qBound(0, ui.fixedResolutionCombo->currentIndex(), int(spiceFixedResolutionItems.size()) - 1);
    return spiceFixedResolutionItems.at(index);
}

/**
 * Makes the fields of the SPICE settings form follow each other, the same way for the
 * settings of a host and for the default settings.
 */
inline void setupSpiceSettingsForm(const Ui::SpicePreferences &ui)
{
    if (QStyle *style = ui.fixedResolutionRadio->style()) {
        const int indent = style->pixelMetric(QStyle::PM_ExclusiveIndicatorWidth, nullptr, ui.fixedResolutionRadio)
            + style->pixelMetric(QStyle::PM_RadioButtonLabelSpacing, nullptr, ui.fixedResolutionRadio);
        ui.fixedResolutionOptionsLayout->setContentsMargins(indent, 0, 0, 0);
    }

    const auto updateDisplayMode = [ui]() {
        const bool isFixed = ui.fixedResolutionRadio->isChecked();
        ui.fixedResolutionOptions->setVisible(isFixed);
        ui.customResolution->setVisible(spiceResolutionFromForm(ui) == SpiceHostPreferences::Resolution::Custom);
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
}

#endif
