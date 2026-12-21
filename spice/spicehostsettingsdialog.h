/*
    SPDX-FileCopyrightText: 2024 KRDC Contributors

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef SPICEHOSTSETTINGSDIALOG_H
#define SPICEHOSTSETTINGSDIALOG_H

#include "hostsettingsdialog.h"
#include "spicehostsettings.h"
#include "ui_spicepreferences.h"

class SpiceHostSettingsDialog : public HostSettingsDialog
{
    Q_OBJECT

public:
    explicit SpiceHostSettingsDialog(const KConfigGroup &configGroup, QObject *parent = nullptr);

protected:
    HostSettings &settings() override;
    QWidget *createProtocolSpecificConfigPage(QWidget *sshTunnelWidget) override;
    void acceptConfig() override;

private:
    SpiceHostSettings m_settings;
    Ui::SpicePreferences spiceUi;
};

#endif // SPICEHOSTSETTINGSDIALOG_H
