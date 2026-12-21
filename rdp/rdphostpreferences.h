/*
SPDX-FileCopyrightText: 2007-2012 Urs Wolfer <uwolfer@kde.org>
SPDX-FileCopyrightText: 2012 AceLan Kao <acelan@acelan.idv.tw>

SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef RDPHOSTPREFERENCES_H
#define RDPHOSTPREFERENCES_H

#include "hostpreferences.h"
#include "ui_rdppreferences.h"

#include <QFileDialog>

#include <algorithm>
#include <array>

class RdpHostPreferences : public HostPreferences
{
    Q_OBJECT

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

    explicit RdpHostPreferences(KConfigGroup configGroup, QObject *parent = nullptr);
    ~RdpHostPreferences() override;

    // Stored value of "Same as This Computer".
    static constexpr int AutoKeyboardLayout = 37;
    static constexpr int LatinAmericanKeyboardLayout = 38;
    // Stored value of the entry that sends characters instead of key positions.
    static constexpr int TextKeyboardLayout = 39;
    // Stored value of US English, used in place of unknown stored values.
    static constexpr int FallbackKeyboardLayout = 7;

    // Stored values in the order of the keyboard layout list. New layouts get a new value, so that saved ones stay valid.
    // clang-format off
    static constexpr std::array<int, 40> keyboardLayoutRows = {
        AutoKeyboardLayout,
        0, 1, 2, 3, 4, 5, 6, 7, 8, LatinAmericanKeyboardLayout,
        9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36,
        TextKeyboardLayout,
    };
    // clang-format on

    static int keyboardLayoutRow(int keyboardLayout)
    {
        auto it = std::ranges::find(keyboardLayoutRows, keyboardLayout);
        if (it == keyboardLayoutRows.end()) {
            it = std::ranges::find(keyboardLayoutRows, FallbackKeyboardLayout);
        }
        return int(it - keyboardLayoutRows.begin());
    }

    static int keyboardLayoutFromRow(int row)
    {
        return keyboardLayoutRows.at(std::max(row, 0));
    }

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
    void setResolution(Resolution resolution);

    ColorDepth colorDepth() const;
    void setColorDepth(ColorDepth colorDepth);

    QString keyboardLayout() const;
    RdpKeyboardLayout rdpKeyboardLayout() const;
    void setKeyboardLayout(const QString &keyboardLayout);

    Sound sound() const;
    void setSound(Sound sound);

    Acceleration acceleration() const;
    void setAcceleration(Acceleration acceleration);

    void setShareMedia(const QString &shareMedia);
    QString shareMedia() const;

    TlsSecLevel tlsSecLevel() const;
    void setTlsSecLevel(TlsSecLevel tlsSecLevel);

    // Proxy settings
    bool useProxy() const;
    void setUseProxy(bool useProxy);

    ProxyProtocol proxyProtocol() const;
    void setProxyProtocol(ProxyProtocol proxyProtocol);

    QString proxyUsername() const;
    void setProxyUsername(const QString &proxyUsername);

    QString proxyPassword() const;
    void setProxyPassword(const QString &proxyPassword);

    QString proxyHost() const;
    void setProxyHost(const QString &proxyHost);

    // Gateway settings
    bool useGateway() const;
    void setUseGateway(bool useGateway);

    GatewayTransportType gatewayTransportType() const;
    void setGatewayTransportType(GatewayTransportType gatewayTransportType);

    QString gatewayUsername() const;
    void setGatewayUsername(const QString &gatewayUsername);

    QString gatewayPassword() const;
    void setGatewayPassword(const QString &gatewayPassword);

    QString gatewayServer() const;
    void setGatewayServer(const QString &gatewayServer);

    QString gatewayDomain() const;
    void setGatewayDomain(const QString &gatewayDomain);

    QString smartcardName() const;
    void setSmartcardName(const QString &smartcardName);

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
    void setDesktopScaleFactor(DesktopScaleFactor desktopScaleFactor);

    int desktopScaleFactorCustom() const;
    void setDesktopScaleFactorCustom(int desktopScaleFactorCustom);

    DeviceScaleFactor deviceScaleFactor() const;
    void setDeviceScaleFactor(DeviceScaleFactor deviceScaleFactor);

protected:
    QWidget *createProtocolSpecificConfigPage(QWidget *sshTunnelWidget) override;
    void acceptConfig() override;

private:
    Ui::RdpPreferences rdpUi;
};

#endif
