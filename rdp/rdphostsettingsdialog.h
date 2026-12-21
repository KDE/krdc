/*
SPDX-FileCopyrightText: 2007-2012 Urs Wolfer <uwolfer@kde.org>
SPDX-FileCopyrightText: 2012 AceLan Kao <acelan@acelan.idv.tw>

SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef RDPHOSTSETTINGSDIALOG_H
#define RDPHOSTSETTINGSDIALOG_H

#include "hostsettingsdialog.h"
#include "rdphostsettings.h"
#include "ui_rdppreferences.h"

class RdpHostSettingsDialog : public HostSettingsDialog
{
    Q_OBJECT

public:
    explicit RdpHostSettingsDialog(const KConfigGroup &configGroup, QObject *parent = nullptr);

protected:
    HostSettings &settings() override;
    QWidget *createProtocolSpecificConfigPage(QWidget *sshTunnelWidget) override;
    void acceptConfig() override;

private:
    RdpHostSettings m_settings;
    Ui::RdpPreferences rdpUi;
};

#endif
