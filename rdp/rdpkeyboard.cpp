/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "rdpkeyboard.h"

#include <KLazyLocalizedString>
#include <KLocalizedString>

#include <QCollator>
#include <QComboBox>
#include <QString>

#include <freerdp/locale/keyboard.h>

#include <algorithm>
#include <utility>

static constexpr int fallbackLayout = 7; // US English

struct Layout {
    int value = 0; // Stored in the settings: never change or reuse one, take the next free one for a new layout
    KLazyLocalizedString name;
    int windowsId = 0;
    const char *xkbLayouts = nullptr; // Separated by spaces; "us(dvorak)" is any variant of us that starts with dvorak
};

// clang-format off
static constexpr Layout layouts[] = {
    {0, kli18n("Arabic (ar)"), KBD_ARABIC_101, "ara"},
    {1, kli18n("Czech (cs)"), KBD_CZECH, "cz"},
    {2, kli18n("Danish (da)"), KBD_DANISH, "dk"},
    {3, kli18n("German (de)"), KBD_GERMAN, "de"},
    {4, kli18n("Swiss German (de-ch)"), KBD_SWISS_GERMAN, "ch"},
    {5, kli18n("American Dvorak (en-dv)"), KBD_UNITED_STATES_DVORAK, "us(dvorak) us(dvp)"},
    {6, kli18n("British English (en-gb)"), KBD_UNITED_KINGDOM, "gb"},
    {7, kli18n("US English (en-us)"), KBD_US, "us au cm cn gh id ng nz ph tw za ca(eng)"},
    {8, kli18n("Spanish (es)"), KBD_SPANISH, "es"},
    {9, kli18n("Estonian (et)"), KBD_ESTONIAN, "ee"},
    {10, kli18n("Finnish (fi)"), KBD_FINNISH, "fi"},
    {11, kli18n("Faroese (fo)"), KBD_DANISH, "fo"},
    {12, kli18n("French (fr)"), KBD_FRENCH, "fr"},
    {13, kli18n("Belgian (fr-be)"), KBD_BELGIAN_FRENCH, "be"},
    {14, kli18n("French Canadian (fr-ca)"), KBD_CANADIAN_FRENCH, "ca"},
    {15, kli18n("Swiss French (fr-ch)"), KBD_SWISS_FRENCH, "ch(fr)"},
    {16, kli18n("Hebrew (he)"), KBD_HEBREW, "il"},
    {17, kli18n("Croatian (hr)"), KBD_CROATIAN, "hr"},
    {18, kli18n("Hungarian (hu)"), KBD_HUNGARIAN, "hu"},
    {19, kli18n("Icelandic (is)"), KBD_ICELANDIC, "is"},
    {20, kli18n("Italian (it)"), KBD_ITALIAN, "it"},
    {21, kli18n("Japanese (ja)"), KBD_JAPANESE, "jp"},
    {22, kli18n("Korean (ko)"), KBD_KOREAN, "kr"},
    {23, kli18n("Lithuanian (lt)"), KBD_LITHUANIAN_IBM, "lt"},
    {24, kli18n("Latvian (lv)"), KBD_LATVIAN, "lv"},
    {25, kli18n("Macedonian (mk)"), KBD_FYRO_MACEDONIAN, "mk"},
    {26, kli18n("Dutch (nl)"), KBD_DUTCH, "nl"},
    {27, kli18n("Belgian Dutch (nl-be)"), KBD_BELGIAN_PERIOD, ""},
    {28, kli18n("Norwegian (no)"), KBD_NORWEGIAN, "no"},
    {29, kli18n("Polish (pl)"), KBD_POLISH_PROGRAMMERS, "pl"},
    {30, kli18n("Portuguese (pt)"), KBD_PORTUGUESE, "pt"},
    {31, kli18n("Brazilian (pt-br)"), KBD_PORTUGUESE_BRAZILIAN_ABNT, "br"},
    {32, kli18n("Russian (ru)"), KBD_RUSSIAN, "ru"},
    {33, kli18n("Slovenian (sl)"), KBD_SLOVENIAN, "si"},
    {34, kli18n("Swedish (sv)"), KBD_SWEDISH, "se"},
    {35, kli18n("Thai (th)"), KBD_THAI_KEDMANEE, "th"},
    {36, kli18n("Turkish (tr)"), KBD_TURKISH_Q, "tr"},
    {38, kli18n("Latin American Spanish (es-419)"), KBD_LATIN_AMERICAN, "latam"},
    // The next free value is 40: RdpKeyboard has 37 and 39.
};
// clang-format on

static int findXkbLayout(const QString &layout, const QString &variant)
{
    for (const Layout &entry : layouts) {
        const auto xkbLayouts = QString::fromLatin1(entry.xkbLayouts).split(QLatin1Char(' '), Qt::SkipEmptyParts);
        for (const QString &xkbLayout : xkbLayouts) {
            const QString entryLayout = xkbLayout.section(QLatin1Char('('), 0, 0);
            const QString entryVariant = xkbLayout.section(QLatin1Char('('), 1).chopped(xkbLayout.endsWith(QLatin1Char(')')) ? 1 : 0);
            if (entryLayout == layout && entryVariant.isEmpty() == variant.isEmpty() && variant.startsWith(entryVariant)) {
                return entry.value;
            }
        }
    }
    return -1;
}

int RdpKeyboard::layoutForXkb(const QString &layout, const QString &variant)
{
    if (layout.isEmpty()) {
        return fallbackLayout;
    }
    if (!variant.isEmpty()) {
        if (const int value = findXkbLayout(layout, variant); value >= 0) {
            return value;
        }
        // Variants that move the letters to other keys
        for (const auto rearranged : {"bepo", "colemak", "dvorak", "ergol", "neo", "norman", "workman"}) {
            if (variant.contains(QLatin1String(rearranged))) {
                return TextLayout;
            }
        }
        if (layout == QLatin1String("tr") && variant == QLatin1String("f")) {
            return TextLayout;
        }
    }
    const int value = findXkbLayout(layout, QString());
    return value >= 0 ? value : TextLayout;
}

int RdpKeyboard::windowsLayoutId(int layout)
{
    const auto entry = std::ranges::find(layouts, layout, &Layout::value);
    return entry != std::end(layouts) ? entry->windowsId : int(KBD_US);
}

void RdpKeyboard::fillComboBox(QComboBox *comboBox)
{
    QList<std::pair<QString, int>> items;
    for (const Layout &layout : layouts) {
        items.append({layout.name.toString(), layout.value});
    }
    std::ranges::sort(items, QCollator(), &std::pair<QString, int>::first);

    comboBox->addItem(i18n("Same as This Computer"), AutoLayout);
    for (const auto &[name, value] : std::as_const(items)) {
        comboBox->addItem(name, value);
    }
    comboBox->addItem(i18nc("@item:inlistbox a keyboard layout that is not listed", "Other (Send as Text)"), TextLayout);
}

void RdpKeyboard::setCurrentLayout(QComboBox *comboBox, int layout)
{
    const int index = comboBox->findData(layout);
    comboBox->setCurrentIndex(index >= 0 ? index : comboBox->findData(fallbackLayout));
}

int RdpKeyboard::currentLayout(const QComboBox *comboBox)
{
    return comboBox->currentData().toInt();
}
