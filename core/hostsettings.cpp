/*
    SPDX-FileCopyrightText: 2007-2010 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2021 Rafał Lalik <rafallalik@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "hostsettings.h"
#include "settings.h"

#ifdef LIBSSH_FOUND
static const char use_ssh_tunnel_config_key[] = "use_ssh_tunnel";
static const char use_ssh_tunnel_loopback_config_key[] = "use_ssh_tunnel_loopback";
static const char ssh_tunnel_port_config_key[] = "ssh_tunnel_port";
static const char ssh_tunnel_user_name_config_key[] = "ssh_tunnel_user_name";
#endif

static const char auto_reconnect_config_key[] = "autoReconnect";

HostSettings::HostSettings(const KConfigGroup &configGroup)
    : m_configGroup(configGroup)
{
    // Obsolete, replaced by "zoomFactor"
    if (m_configGroup.hasKey("scaleFactor")) {
        m_configGroup.deleteEntry("scaleFactor");
    }
}

HostSettings::~HostSettings() = default;

KConfigGroup HostSettings::configGroup() const
{
    return m_configGroup;
}

bool HostSettings::hostConfigured() const
{
    return m_configGroup.hasKey("showConfigAgain");
}

void HostSettings::setShowConfigAgain(bool show)
{
    m_configGroup.writeEntry("showConfigAgain", show);
}

bool HostSettings::showConfigAgain() const
{
    return m_configGroup.readEntry("showConfigAgain", true);
}

void HostSettings::setWalletSupport(bool walletSupport)
{
    m_configGroup.writeEntry("walletSupport", walletSupport);
}

bool HostSettings::walletSupport() const
{
    return m_configGroup.readEntry("walletSupport", true);
}

void HostSettings::setHeight(int height)
{
    if (height >= 0) {
        m_configGroup.writeEntry("height", height);
    }
}

int HostSettings::height() const
{
    return m_configGroup.readEntry("height", Settings::height());
}

void HostSettings::setWidth(int width)
{
    if (width >= 0) {
        m_configGroup.writeEntry("width", width);
    }
}

int HostSettings::width() const
{
    return m_configGroup.readEntry("width", Settings::width());
}

bool HostSettings::fullscreenScale() const
{
    return m_configGroup.readEntry("fullscreenScale", false);
}

void HostSettings::setFullscreenScale(bool scale)
{
    m_configGroup.writeEntry("fullscreenScale", scale);
}

bool HostSettings::windowedScale() const
{
    return m_configGroup.readEntry("windowedScale", false);
}

void HostSettings::setWindowedScale(bool scale)
{
    m_configGroup.writeEntry("windowedScale", scale);
}

int HostSettings::zoomFactor() const
{
    return m_configGroup.readEntry("zoomFactor", 100);
}

void HostSettings::setZoomFactor(int percent)
{
    m_configGroup.writeEntry("zoomFactor", percent);
}

bool HostSettings::showLocalCursor() const
{
    return m_configGroup.readEntry("showLocalCursor", false);
}

void HostSettings::setShowLocalCursor(bool show)
{
    m_configGroup.writeEntry("showLocalCursor", show);
}

bool HostSettings::viewOnly() const
{
    return m_configGroup.readEntry("viewOnly", false);
}

void HostSettings::setViewOnly(bool view)
{
    m_configGroup.writeEntry("viewOnly", view);
}

bool HostSettings::clipboardSharing() const
{
    return m_configGroup.readEntry("clipboardSharing", true);
}

void HostSettings::setClipboardSharing(bool share)
{
    m_configGroup.writeEntry("clipboardSharing", share);
}

bool HostSettings::autoReconnect(const KConfigGroup &configGroup)
{
    return configGroup.readEntry(auto_reconnect_config_key, Settings::autoReconnect());
}

void HostSettings::setAutoReconnect(KConfigGroup configGroup, bool reconnect)
{
    configGroup.writeEntry(auto_reconnect_config_key, reconnect);
}

#ifdef LIBSSH_FOUND
bool HostSettings::useSshTunnel() const
{
    return m_configGroup.readEntry(use_ssh_tunnel_config_key, false);
}

void HostSettings::setUseSshTunnel(bool useSshTunnel)
{
    m_configGroup.writeEntry(use_ssh_tunnel_config_key, useSshTunnel);
}

bool HostSettings::useSshTunnelLoopback() const
{
    return m_configGroup.readEntry(use_ssh_tunnel_loopback_config_key, false);
}

void HostSettings::setUseSshTunnelLoopback(bool useSshTunnelLoopback)
{
    m_configGroup.writeEntry(use_ssh_tunnel_loopback_config_key, useSshTunnelLoopback);
}

int HostSettings::sshTunnelPort() const
{
    return m_configGroup.readEntry(ssh_tunnel_port_config_key, 22);
}

void HostSettings::setSshTunnelPort(int port)
{
    m_configGroup.writeEntry(ssh_tunnel_port_config_key, port);
}

QString HostSettings::sshTunnelUserName() const
{
    return m_configGroup.readEntry(ssh_tunnel_user_name_config_key, QString());
}

void HostSettings::setSshTunnelUserName(const QString &userName)
{
    m_configGroup.writeEntry(ssh_tunnel_user_name_config_key, userName);
}
#endif
