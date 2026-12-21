/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef RDPKEYBOARD_H
#define RDPKEYBOARD_H

class QComboBox;
class QString;

/** The keyboard layouts offered for RDP, identified by the value that is stored in the settings. */
namespace RdpKeyboard
{
/** Stored value of "Same as This Computer". */
inline constexpr int AutoLayout = 37;
/** Stored value of "Other (Send as Text)". */
inline constexpr int TextLayout = 39;

void fillComboBox(QComboBox *comboBox);
/** Selects @p layout, or US English if it is unknown. */
void setCurrentLayout(QComboBox *comboBox, int layout);
int currentLayout(const QComboBox *comboBox);

/** The layout to use for an XKB layout: TextLayout without an RDP equivalent, US English if @p layout is empty. */
int layoutForXkb(const QString &layout, const QString &variant);

/** The Windows ID of @p layout, US English if it is unknown or has none. */
int windowsLayoutId(int layout);
}

#endif
