/*
    SPDX-FileCopyrightText: 2024 KRDC Contributors

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef SPICEHOSTPREFERENCES_H
#define SPICEHOSTPREFERENCES_H

#include "hostpreferences.h"
#include "spicehostsettings.h"
#include "ui_spicepreferences.h"

class SpiceHostPreferences : public HostPreferences
{
    Q_OBJECT

public:
    explicit SpiceHostPreferences(KConfigGroup configGroup, QObject *parent = nullptr);
    ~SpiceHostPreferences() override;

protected:
    HostSettings &settings() override;
    QWidget *createProtocolSpecificConfigPage(QWidget *sshTunnelWidget) override;
    void acceptConfig() override;

private:
    SpiceHostSettings m_settings;
    Ui::SpicePreferences spiceUi;
};

#endif // SPICEHOSTPREFERENCES_H
