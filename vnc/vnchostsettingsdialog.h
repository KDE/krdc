/*
    SPDX-FileCopyrightText: 2007 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef VNCHOSTSETTINGSDIALOG_H
#define VNCHOSTSETTINGSDIALOG_H

#include "hostsettingsdialog.h"
#include "vnchostsettings.h"
#include "vncsettingsform.h"

class VncHostSettingsDialog : public HostSettingsDialog
{
    Q_OBJECT

public:
    explicit VncHostSettingsDialog(const KConfigGroup &configGroup, QObject *parent = nullptr);

protected:
    HostSettings &settings() override;
    QWidget *createProtocolSpecificConfigPage(QWidget *sshTunnelWidget) override;
    void acceptConfig() override;

private:
    VncHostSettings m_settings;
    VncSettingsForm m_form;
};

#endif
