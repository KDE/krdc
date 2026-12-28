/*
SPDX-FileCopyrightText: 2007-2012 Urs Wolfer <uwolfer@kde.org>
SPDX-FileCopyrightText: 2012 AceLan Kao <acelan@acelan.idv.tw>

SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef RDPHOSTSETTINGS_H
#define RDPHOSTSETTINGS_H

#include "hostsettings.h"
#include "settings.h"

#include <QUrl>

class RdpHostSettings : public HostSettings
{
public:
    enum class Resolution {
        Small,
        Medium,
        Large,
        MatchWindow,
        MatchScreen,
        Custom,
        AllScreens,
        FixedWindow, // Current window size on connect only, without dynamic resizing
    };

    enum class Sound {
        Local,
        Remote,
        Disabled,
    };

    enum class Acceleration {
        Auto,
        ForceGraphicsPipeline,
        ForceRemoteFx,
        Disabled,
    };

    enum class ColorDepth {
        Auto,
        Depth32,
        Depth24,
        Depth16,
        Depth8,
    };

    enum class TlsSecLevel {
        Any,
        Bit80,
        Bit112,
        Bit128,
        Bit192,
        Bit256,
    };

    enum class ProxyProtocol {
        HTTP,
        SOCKS
    };

    enum class GatewayTransportType {
        Auto,
        HTTP,
        RPC
    };

    enum class DesktopScaleFactor {
        Auto,
        DoNotScale,
        Custom
    };

    enum class DeviceScaleFactor {
        Auto,
        Factor100,
        Factor140,
        Factor180
    };

    enum class CursorScaleFactor {
        Auto,
        DoNotScale,
        Custom
    };

    explicit RdpHostSettings(const KConfigGroup &configGroup);

    struct RdpKeyboardLayout {
        int id;
        bool sendText; // Send characters, as the server has no such layout
    };

    bool scaleToSize() const;
    void setScaleToSize(bool scale);

    bool consoleMode() const;
    void setConsoleMode(bool enabled);

    bool preventSessionLock() const;
    void setPreventSessionLock(bool enabled);

    Resolution resolution() const;
    void setResolution(Resolution value);

    ColorDepth colorDepth() const;
    void setColorDepth(ColorDepth value);

    int keyboardLayout() const;
    RdpKeyboardLayout rdpKeyboardLayout() const;
    void setKeyboardLayout(int value);

    Sound sound() const;
    void setSound(Sound value);

    Acceleration acceleration() const;
    void setAcceleration(Acceleration value);

    void setShareMedia(const QString &value);
    QString shareMedia() const;

    TlsSecLevel tlsSecLevel() const;
    void setTlsSecLevel(TlsSecLevel value);

    // Proxy settings
    /** Whether connections go through the proxy: it is turned on and has an address. */
    bool useProxy() const;
    void setUseProxy(bool value);

    ProxyProtocol proxyProtocol() const;
    void setProxyProtocol(ProxyProtocol value);

    QString proxyUsername() const;
    void setProxyUsername(const QString &value);

    QString proxyPassword() const;
    void setProxyPassword(const QString &value);

    QString proxyHost() const;
    void setProxyHost(const QString &value);

    /**
     * Parses the address of a gateway or proxy server. Returns an empty URL if it can't be used, as
     * FreeRDP connects directly if the host name is missing.
     */
    static QUrl parseServerAddress(const QString &address);

    // Gateway settings
    /** Whether connections go through the gateway: it is turned on and has an address. */
    bool useGateway() const;
    void setUseGateway(bool value);

    GatewayTransportType gatewayTransportType() const;
    void setGatewayTransportType(GatewayTransportType value);

    QString gatewayUsername() const;
    void setGatewayUsername(const QString &value);

    QString gatewayPassword() const;
    void setGatewayPassword(const QString &value);

    QString gatewayServer() const;
    void setGatewayServer(const QString &value);

    QString gatewayDomain() const;
    void setGatewayDomain(const QString &value);

    QString smartcardName() const;
    void setSmartcardName(const QString &value);

    bool sharePrinters() const;
    void setSharePrinters(bool enabled);

    bool securityNLA() const;
    void setSecurityNLA(bool enabled);

    bool securityTLS() const;
    void setSecurityTLS(bool enabled);

    bool securityRDP() const;
    void setSecurityRDP(bool enabled);

    bool securityEXT() const;
    void setSecurityEXT(bool enabled);

    QString authPkgList() const;

    bool useDefaultKerberosRealm() const;
    void setUseDefaultKerberosRealm(bool enabled);

    bool authPkgKerberos() const;
    void setAuthPkgKerberos(bool enabled);
    bool authPkgNtlm() const;
    void setAuthPkgNtlm(bool enabled);
    bool authPkgU2u() const;
    void setAuthPkgU2u(bool enabled);

    DesktopScaleFactor desktopScaleFactor() const;
    void setDesktopScaleFactor(DesktopScaleFactor value);

    int desktopScaleFactorCustom() const;
    void setDesktopScaleFactorCustom(int value);

    DeviceScaleFactor deviceScaleFactor() const;
    void setDeviceScaleFactor(DeviceScaleFactor value);

    CursorScaleFactor cursorScaleFactor() const;
    void setCursorScaleFactor(CursorScaleFactor value);

    int cursorScaleFactorCustom() const;
    void setCursorScaleFactorCustom(int value);
};

/**
 * The settings page of older versions saved the shared folder as a URL, which FreeRDP does not
 * accept. Returns the folder that @p stored stands for.
 */
inline QString migratedShareMedia(const QString &stored)
{
    const QUrl url(stored);
    return url.isLocalFile() ? url.toLocalFile() : stored;
}

/**
 * Before UseGateway and UseProxy, a route was used whenever its server was set, and the shared
 * folder needs migratedShareMedia(). The default settings drop a value left at its default, so
 * the group is marked once it is migrated. Only the migrated settings are written, so that other
 * settings that are changed but not saved yet stay unsaved.
 */
inline void migrateRdpDefaults()
{
    KConfigSkeleton *settings = Settings::self();
    KConfigGroup group = settings->config()->group(QStringLiteral("RDP"));
    if (group.readEntry("defaultsMigrated", false)) {
        return;
    }
    group.writeEntry("defaultsMigrated", true);
    Settings::setUseGateway(!Settings::gatewayServer().isEmpty());
    Settings::setUseProxy(!Settings::proxyHost().isEmpty());
    Settings::setShareMedia(migratedShareMedia(Settings::shareMedia()));
    for (const QString &name : {QStringLiteral("UseGateway"), QStringLiteral("UseProxy"), QStringLiteral("ShareMedia")}) {
        settings->findItem(name)->writeConfig(settings->config());
    }
    settings->config()->sync();
}

#endif
