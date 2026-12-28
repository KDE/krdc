/*
    SPDX-FileCopyrightText: 2007-2012 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2012 AceLan Kao <acelan@acelan.idv.tw>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "rdphostsettingsdialog.h"
#include "rdpkeyboard.h"
#include "rdpsettingsform.h"

RdpHostSettingsDialog::RdpHostSettingsDialog(const KConfigGroup &configGroup, QObject *parent)
    : HostSettingsDialog(parent)
    , m_settings(configGroup)
{
}

HostSettings &RdpHostSettingsDialog::settings()
{
    return m_settings;
}

QWidget *RdpHostSettingsDialog::createProtocolSpecificConfigPage(QWidget *sshTunnelWidget)
{
    QWidget *rdpPage = new QWidget();
    rdpUi.setupUi(rdpPage);
    if (sshTunnelWidget) {
        rdpUi.sshTunnelLayout->addWidget(sshTunnelWidget);
    } else {
        rdpUi.sshTunnelSection->hide();
    }
    addQuickSetting(rdpUi.resolutionField);
    addQuickSetting(rdpUi.kcfg_Sound);
    addQuickSetting(rdpUi.kcfg_ShareMedia);
    addLiveSetting(rdpUi.kcfg_CursorScaleFactor);
    addLiveSetting(rdpUi.kcfg_CursorScaleFactorCustom);
    const auto isValidAddress = [](const QString &address) {
        return !RdpHostSettings::parseServerAddress(address).isEmpty();
    };
    addRequiredField(rdpUi.kcfg_GatewayServer, rdpUi.kcfg_UseGateway, isValidAddress);
    addRequiredField(rdpUi.kcfg_ProxyHost, rdpUi.kcfg_UseProxy, isValidAddress);

    rdpUi.kcfg_ScaleToSize->setChecked(m_settings.scaleToSize());
    rdpUi.kcfg_ConsoleMode->setChecked(m_settings.consoleMode());
    rdpUi.kcfg_PreventSessionLock->setChecked(m_settings.preventSessionLock());
    rdpUi.kcfg_Height->setValue(m_settings.height());
    rdpUi.kcfg_Width->setValue(m_settings.width());
    applyResolutionToForm(rdpUi, m_settings.resolution());
    rdpUi.kcfg_Acceleration->setCurrentIndex(int(m_settings.acceleration()));
    rdpUi.kcfg_ColorDepth->setCurrentIndex(int(m_settings.colorDepth()));
    rdpUi.kcfg_DesktopScaleFactor->setCurrentIndex(int(m_settings.desktopScaleFactor()));
    rdpUi.kcfg_DesktopScaleFactorCustom->setValue(m_settings.desktopScaleFactorCustom());
    rdpUi.kcfg_DeviceScaleFactor->setCurrentIndex(int(m_settings.deviceScaleFactor()));
    rdpUi.kcfg_CursorScaleFactor->setCurrentIndex(int(m_settings.cursorScaleFactor()));
    rdpUi.kcfg_CursorScaleFactorCustom->setValue(m_settings.cursorScaleFactorCustom());
    RdpKeyboard::fillComboBox(rdpUi.kcfg_KeyboardLayout);
    RdpKeyboard::setCurrentLayout(rdpUi.kcfg_KeyboardLayout, m_settings.keyboardLayout());
    rdpUi.kcfg_Sound->setCurrentIndex(int(m_settings.sound()));
    rdpUi.kcfg_ShareMedia->setFolder(m_settings.shareMedia());
    rdpUi.kcfg_TlsSecLevel->setCurrentIndex(int(m_settings.tlsSecLevel()));
    rdpUi.kcfg_UseProxy->setChecked(m_settings.useProxy());
    rdpUi.kcfg_ProxyProtocol->setCurrentIndex(int(m_settings.proxyProtocol()));
    rdpUi.kcfg_ProxyUsername->setText(m_settings.proxyUsername());
    rdpUi.kcfg_ProxyPassword->setPassword(m_settings.proxyPassword());
    rdpUi.kcfg_ProxyHost->setText(m_settings.proxyHost());
    rdpUi.kcfg_UseGateway->setChecked(m_settings.useGateway());
    rdpUi.kcfg_GatewayTransportType->setCurrentIndex(int(m_settings.gatewayTransportType()));
    rdpUi.kcfg_GatewayUsername->setText(m_settings.gatewayUsername());
    rdpUi.kcfg_GatewayPassword->setPassword(m_settings.gatewayPassword());
    rdpUi.kcfg_GatewayServer->setText(m_settings.gatewayServer());
    rdpUi.kcfg_GatewayDomain->setText(m_settings.gatewayDomain());
    rdpUi.kcfg_SmartcardName->setReaderName(m_settings.smartcardName());
    rdpUi.kcfg_SharePrinters->setChecked(m_settings.sharePrinters());
    rdpUi.kcfg_SecurityNLA->setChecked(m_settings.securityNLA());
    rdpUi.kcfg_SecurityTLS->setChecked(m_settings.securityTLS());
    rdpUi.kcfg_SecurityRDP->setChecked(m_settings.securityRDP());
    rdpUi.kcfg_SecurityEXT->setChecked(m_settings.securityEXT());
    rdpUi.kcfg_AuthPkgKerberos->setChecked(m_settings.authPkgKerberos());
    rdpUi.kcfg_AuthPkgNtlm->setChecked(m_settings.authPkgNtlm());
    rdpUi.kcfg_AuthPkgU2u->setChecked(m_settings.authPkgU2u());
    rdpUi.kcfg_UseDefaultKerberosRealm->setChecked(m_settings.useDefaultKerberosRealm());

    setupRdpSettingsForm(rdpUi);

    return rdpPage;
}

void RdpHostSettingsDialog::acceptConfig()
{
    HostSettingsDialog::acceptConfig();

    m_settings.setScaleToSize(rdpUi.kcfg_ScaleToSize->isChecked());
    m_settings.setConsoleMode(rdpUi.kcfg_ConsoleMode->isChecked());
    m_settings.setPreventSessionLock(rdpUi.kcfg_PreventSessionLock->isChecked());
    m_settings.setWidth(rdpUi.kcfg_Width->value());
    m_settings.setHeight(rdpUi.kcfg_Height->value());
    m_settings.setResolution(resolutionFromForm(rdpUi));
    m_settings.setAcceleration(RdpHostSettings::Acceleration(rdpUi.kcfg_Acceleration->currentIndex()));
    m_settings.setColorDepth(RdpHostSettings::ColorDepth(rdpUi.kcfg_ColorDepth->currentIndex()));
    m_settings.setDesktopScaleFactor(RdpHostSettings::DesktopScaleFactor(rdpUi.kcfg_DesktopScaleFactor->currentIndex()));
    m_settings.setDesktopScaleFactorCustom(rdpUi.kcfg_DesktopScaleFactorCustom->value());
    m_settings.setDeviceScaleFactor(RdpHostSettings::DeviceScaleFactor(rdpUi.kcfg_DeviceScaleFactor->currentIndex()));
    m_settings.setCursorScaleFactor(RdpHostSettings::CursorScaleFactor(rdpUi.kcfg_CursorScaleFactor->currentIndex()));
    m_settings.setCursorScaleFactorCustom(rdpUi.kcfg_CursorScaleFactorCustom->value());
    m_settings.setKeyboardLayout(RdpKeyboard::currentLayout(rdpUi.kcfg_KeyboardLayout));
    m_settings.setSound(RdpHostSettings::Sound(rdpUi.kcfg_Sound->currentIndex()));
    m_settings.setShareMedia(rdpUi.kcfg_ShareMedia->folder());
    m_settings.setTlsSecLevel(RdpHostSettings::TlsSecLevel(rdpUi.kcfg_TlsSecLevel->currentIndex()));
    m_settings.setUseProxy(rdpUi.kcfg_UseProxy->isChecked());
    m_settings.setProxyProtocol(RdpHostSettings::ProxyProtocol(rdpUi.kcfg_ProxyProtocol->currentIndex()));
    m_settings.setProxyUsername(rdpUi.kcfg_ProxyUsername->text());
    m_settings.setProxyPassword(rdpUi.kcfg_ProxyPassword->password());
    m_settings.setProxyHost(rdpUi.kcfg_ProxyHost->text());
    m_settings.setUseGateway(rdpUi.kcfg_UseGateway->isChecked());
    m_settings.setGatewayTransportType(RdpHostSettings::GatewayTransportType(rdpUi.kcfg_GatewayTransportType->currentIndex()));
    m_settings.setGatewayUsername(rdpUi.kcfg_GatewayUsername->text());
    m_settings.setGatewayPassword(rdpUi.kcfg_GatewayPassword->password());
    m_settings.setGatewayServer(rdpUi.kcfg_GatewayServer->text());
    m_settings.setGatewayDomain(rdpUi.kcfg_GatewayDomain->text());
    m_settings.setSmartcardName(rdpUi.kcfg_SmartcardName->readerName());
    m_settings.setSharePrinters(rdpUi.kcfg_SharePrinters->isChecked());
    m_settings.setSecurityNLA(rdpUi.kcfg_SecurityNLA->isChecked());
    m_settings.setSecurityTLS(rdpUi.kcfg_SecurityTLS->isChecked());
    m_settings.setSecurityRDP(rdpUi.kcfg_SecurityRDP->isChecked());
    m_settings.setSecurityEXT(rdpUi.kcfg_SecurityEXT->isChecked());
    m_settings.setAuthPkgKerberos(rdpUi.kcfg_AuthPkgKerberos->isChecked());
    m_settings.setAuthPkgNtlm(rdpUi.kcfg_AuthPkgNtlm->isChecked());
    m_settings.setAuthPkgU2u(rdpUi.kcfg_AuthPkgU2u->isChecked());
    m_settings.setUseDefaultKerberosRealm(rdpUi.kcfg_UseDefaultKerberosRealm->isChecked());
}
