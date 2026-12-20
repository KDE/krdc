/*
    SPDX-FileCopyrightText: 2024 KRDC Contributors

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef SPICEPREFERENCES_H
#define SPICEPREFERENCES_H

#include "ui_spicepreferences.h"

#include <KCModule>

class SpicePreferences : public KCModule
{
    Q_OBJECT

public:
    explicit SpicePreferences(QObject *parent);
    ~SpicePreferences() override;

    void save() override;
    void load() override;
    void defaults() override;

private:
    void updateResolutionState();

    Ui::SpicePreferences m_ui;
};

#endif // SPICEPREFERENCES_H
