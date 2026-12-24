/*
    SPDX-FileCopyrightText: 2007 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2021 Rafał Lalik <rafallalik@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef HOSTSETTINGS_H
#define HOSTSETTINGS_H

#include "krdccore_export.h"

#include <KConfigGroup>

/** The settings of one host, read from and written to its group in krdcrc. */
class KRDCCORE_EXPORT HostSettings
{
    Q_DISABLE_COPY_MOVE(HostSettings)

public:
    explicit HostSettings(const KConfigGroup &configGroup);
    virtual ~HostSettings();

    KConfigGroup configGroup() const;

    /** Whether the host settings were saved before. */
    bool hostConfigured() const;

    bool showConfigAgain() const;
    void setShowConfigAgain(bool show);

    // Default for the remember checkbox; saved credentials can still be used.
    bool walletSupport() const;
    void setWalletSupport(bool value);

    /** Whether scaling is enabled when session is full screen */
    bool fullscreenScale() const;
    void setFullscreenScale(bool scale);

    /** Whether scaling is enabled when session is not full screen */
    virtual bool windowedScale() const;
    virtual void setWindowedScale(bool scale);

    /** The side a fixed zoom keeps fitting to the window, when not scaling */
    enum class Fit {
        None,
        Width,
        Height,
    };

    Fit fullscreenFit() const;
    void setFullscreenFit(Fit fit);

    Fit windowedFit() const;
    void setWindowedFit(Fit fit);

    /** Zoom in percent when not scaling; 100 is the actual size */
    int zoomFactor() const;
    void setZoomFactor(int percent);

    virtual bool showLocalCursor() const;
    void setShowLocalCursor(bool show);

    bool viewOnly() const;
    void setViewOnly(bool view);

    bool clipboardSharing() const;
    void setClipboardSharing(bool share);

    /** Whether to reconnect when the connection is lost; follows the global setting until set for the host. */
    static bool autoReconnect(const KConfigGroup &configGroup);
    static void setAutoReconnect(KConfigGroup configGroup, bool reconnect);

    /** Saved height. Generally used for the viewsize. */
    virtual int height() const;
    void setHeight(int value);
    /** Saved width. Generally used for the viewsize. */
    virtual int width() const;
    void setWidth(int value);

#ifdef LIBSSH_FOUND
    bool useSshTunnel() const;
    void setUseSshTunnel(bool value);
    bool useSshTunnelLoopback() const;
    void setUseSshTunnelLoopback(bool value);
    int sshTunnelPort() const;
    void setSshTunnelPort(int port);
    QString sshTunnelUserName() const;
    void setSshTunnelUserName(const QString &userName);
#endif

protected:
    KConfigGroup m_configGroup;
};

#endif
