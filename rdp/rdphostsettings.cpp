/*
    SPDX-FileCopyrightText: 2007-2012 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2012 AceLan Kao <acelan@acelan.idv.tw>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "rdphostsettings.h"
#include "rdpkeyboard.h"

#include "krdc_debug.h"

#include <KConfig>

#ifdef HAVE_DBUS
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingReply>
#endif

// One-shot migration of the old free-text "authPkgList" entry (e.g.
// "!ntlm,kerberos") into the per-package boolean entries. Runs once per
// host group; afterwards the legacy entry is gone.
static void migrateAuthPkgList(KConfigGroup &group)
{
    if (group.hasKey("authPkgKerberos") || group.hasKey("authPkgNtlm") || group.hasKey("authPkgU2u")) {
        return;
    }
    const QString legacy = group.readEntry("authPkgList", QString());
    if (legacy.isEmpty()) {
        return;
    }
    group.deleteEntry("authPkgList");
    if (legacy.compare(QLatin1String("none"), Qt::CaseInsensitive) == 0) {
        return;
    }
    const auto tokens = legacy.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString &token : tokens) {
        const bool denied = token.trimmed().startsWith(QLatin1Char('!'));
        const QString name = token.trimmed().remove(QLatin1Char('!')).toLower();
        if (name == QLatin1String("kerberos")) {
            group.writeEntry("authPkgKerberos", !denied);
        } else if (name == QLatin1String("ntlm")) {
            group.writeEntry("authPkgNtlm", !denied);
        } else if (name == QLatin1String("u2u")) {
            group.writeEntry("authPkgU2u", !denied);
        }
    }
}

// Before "useGateway" and "useProxy", a route was used whenever its server was set, and the
// shared folder needs migratedShareMedia(). Saving a host writes "useGateway", so a host without
// it was saved by an older version; "settingsMigrated" marks one that is already migrated, as a
// host may have none of the keys that are migrated. Settings a host does not have follow the
// default settings, which migrateRdpDefaults() handles.
static void migrateHostSettings(KConfigGroup &group)
{
    if (!group.exists() || group.hasKey("useGateway") || group.hasKey("settingsMigrated")) {
        return;
    }
    group.writeEntry("settingsMigrated", true);
    if (group.hasKey("gatewayServer")) {
        group.writeEntry("useGateway", !group.readEntry("gatewayServer", QString()).isEmpty());
    }
    if (group.hasKey("proxyHost")) {
        group.writeEntry("useProxy", !group.readEntry("proxyHost", QString()).isEmpty());
    }
    if (group.hasKey("shareMedia")) {
        group.writeEntry("shareMedia", migratedShareMedia(group.readEntry("shareMedia", QString())));
    }
}

struct XkbLayouts {
    QStringList layouts;
    QStringList variants;
};

// Returns the layouts that the session applies, in the order that Plasma switches between them.
static XkbLayouts configuredLayouts()
{
    // Plasma applies the layouts from kxkbrc on X11 and Wayland when the user configured them.
    // Other desktops ignore kxkbrc, which may be left over from an earlier Plasma session.
    if (qEnvironmentVariable("XDG_CURRENT_DESKTOP").split(QLatin1Char(':')).contains(QLatin1String("KDE"))) {
        const KConfig kxkbConfig(QStringLiteral("kxkbrc"), KConfig::NoGlobals);
        const KConfigGroup kxkbLayout = kxkbConfig.group(QStringLiteral("Layout"));
        if (kxkbLayout.readEntry("Use", false)) {
            return {kxkbLayout.readEntry("LayoutList", QStringList()), kxkbLayout.readEntry("VariantList", QStringList())};
        }
    }

    // Otherwise the Wayland session uses the system layout, which Plasma passes on in these variables.
    return {qEnvironmentVariable("XKB_DEFAULT_LAYOUT").split(QLatin1Char(',')), qEnvironmentVariable("XKB_DEFAULT_VARIANT").split(QLatin1Char(','))};
}

#ifdef HAVE_DBUS
// Reads the active layout from Plasma, which the user may have switched away from the first configured one.
static bool activePlasmaLayout(qsizetype &index, QString &layout)
{
    const auto call = [](const QString &method) {
        const QDBusMessage message =
            QDBusMessage::createMethodCall(QStringLiteral("org.kde.keyboard"), QStringLiteral("/Layouts"), QStringLiteral("org.kde.KeyboardLayouts"), method);
        // This runs while connecting, so do not hold up the user for long.
        return QDBusConnection::sessionBus().asyncCall(message, 500);
    };

    QDBusPendingReply<uint> indexReply = call(QStringLiteral("getLayout"));
    QDBusPendingCall listCall = call(QStringLiteral("getLayoutsList"));
    indexReply.waitForFinished();
    listCall.waitForFinished();
    if (indexReply.isError() || listCall.isError()) {
        return false;
    }
    const QDBusMessage listReply = listCall.reply();
    if (listReply.arguments().isEmpty()) {
        return false;
    }

    // Each entry is (short name, display name, long name). The list does not include variants.
    const QDBusArgument list = listReply.arguments().constFirst().value<QDBusArgument>();
    QStringList layouts;
    list.beginArray();
    while (!list.atEnd()) {
        QString shortName;
        QString displayName;
        QString longName;
        list.beginStructure();
        list >> shortName >> displayName >> longName;
        list.endStructure();
        layouts << shortName;
    }
    list.endArray();

    // The layouts may have changed between the two calls.
    if (indexReply.value() >= uint(layouts.size())) {
        return false;
    }
    index = indexReply.value();
    layout = layouts.at(index);
    return true;
}
#endif

// Returns the RDP keyboard layout for the user's active layout.
static int systemKeyboardLayout()
{
    const XkbLayouts configured = configuredLayouts();
    qsizetype index = 0;
    QString layout = configured.layouts.value(0).trimmed();

#ifdef HAVE_DBUS
    activePlasmaLayout(index, layout);
#endif

    // Plasma reports only the layout, so take the variant from the configured layouts when they agree.
    const QString variant = configured.layouts.value(index).trimmed() == layout ? configured.variants.value(index).trimmed() : QString();

    const int rdpLayout = RdpKeyboard::layoutForXkb(layout, variant);
    qCDebug(KRDC) << "Active keyboard layout" << layout << variant << "maps to RDP keyboard layout" << rdpLayout;
    return rdpLayout;
}

RdpHostSettings::RdpHostSettings(const KConfigGroup &configGroup)
    : HostSettings(configGroup)
{
    migrateAuthPkgList(m_configGroup);
    migrateRdpDefaults();
    migrateHostSettings(m_configGroup);
}

bool RdpHostSettings::scaleToSize() const
{
    return m_configGroup.readEntry("scaleToSize", Settings::scaleToSize());
}

void RdpHostSettings::setScaleToSize(bool scale)
{
    m_configGroup.writeEntry("scaleToSize", scale);
}

bool RdpHostSettings::consoleMode() const
{
    return m_configGroup.readEntry("consoleMode", Settings::consoleMode());
}

void RdpHostSettings::setConsoleMode(bool enabled)
{
    m_configGroup.writeEntry("consoleMode", enabled);
}

bool RdpHostSettings::preventSessionLock() const
{
    return m_configGroup.readEntry("PreventSessionLock", Settings::preventSessionLock());
}

void RdpHostSettings::setPreventSessionLock(bool enabled)
{
    m_configGroup.writeEntry("PreventSessionLock", enabled);
}

RdpHostSettings::Resolution RdpHostSettings::resolution() const
{
    return Resolution(m_configGroup.readEntry("resolution", Settings::resolution()));
}

void RdpHostSettings::setResolution(Resolution value)
{
    m_configGroup.writeEntry("resolution", int(value));
}

RdpHostSettings::Acceleration RdpHostSettings::acceleration() const
{
    return Acceleration(m_configGroup.readEntry("acceleration", Settings::acceleration()));
}

void RdpHostSettings::setAcceleration(Acceleration value)
{
    m_configGroup.writeEntry("acceleration", int(value));
}

void RdpHostSettings::setColorDepth(ColorDepth value)
{
    m_configGroup.writeEntry("colorDepth", int(value));
}

RdpHostSettings::ColorDepth RdpHostSettings::colorDepth() const
{
    return ColorDepth(m_configGroup.readEntry("colorDepth", Settings::colorDepth()));
}

void RdpHostSettings::setKeyboardLayout(int value)
{
    m_configGroup.writeEntry("keyboardLayout", value);
}

int RdpHostSettings::keyboardLayout() const
{
    return m_configGroup.readEntry("keyboardLayout", Settings::keyboardLayout());
}

RdpHostSettings::RdpKeyboardLayout RdpHostSettings::rdpKeyboardLayout() const
{
    int layout = keyboardLayout();
    if (layout == RdpKeyboard::AutoLayout) {
        layout = systemKeyboardLayout();
    }
    return {RdpKeyboard::windowsLayoutId(layout), layout == RdpKeyboard::TextLayout};
}

void RdpHostSettings::setSound(Sound value)
{
    m_configGroup.writeEntry("sound", int(value));
}

RdpHostSettings::Sound RdpHostSettings::sound() const
{
    return Sound(m_configGroup.readEntry("sound", Settings::sound()));
}

void RdpHostSettings::setShareMedia(const QString &value)
{
    m_configGroup.writeEntry("shareMedia", value);
}

QString RdpHostSettings::shareMedia() const
{
    return m_configGroup.readEntry("shareMedia", Settings::shareMedia());
}

void RdpHostSettings::setTlsSecLevel(TlsSecLevel value)
{
    m_configGroup.writeEntry("tlsSecLevel", int(value));
}

RdpHostSettings::TlsSecLevel RdpHostSettings::tlsSecLevel() const
{
    return TlsSecLevel(m_configGroup.readEntry("tlsSecLevel", Settings::tlsSecLevel()));
}

// Proxy settings
bool RdpHostSettings::useProxy() const
{
    return m_configGroup.readEntry("useProxy", Settings::useProxy()) && !proxyHost().trimmed().isEmpty();
}
void RdpHostSettings::setUseProxy(bool value)
{
    m_configGroup.writeEntry("useProxy", value);
}

RdpHostSettings::ProxyProtocol RdpHostSettings::proxyProtocol() const
{
    return ProxyProtocol(m_configGroup.readEntry("proxyProtocol", Settings::proxyProtocol()));
}

void RdpHostSettings::setProxyProtocol(RdpHostSettings::ProxyProtocol value)
{
    m_configGroup.writeEntry("proxyProtocol", int(value));
}

QString RdpHostSettings::proxyUsername() const
{
    return QString(m_configGroup.readEntry("proxyUsername", Settings::proxyUsername()));
}
void RdpHostSettings::setProxyUsername(const QString &value)
{
    m_configGroup.writeEntry("proxyUsername", value);
}

QString RdpHostSettings::proxyPassword() const
{
    return QString(m_configGroup.readEntry("proxyPassword", Settings::proxyPassword()));
}
void RdpHostSettings::setProxyPassword(const QString &value)
{
    m_configGroup.writeEntry("proxyPassword", value);
}

QString RdpHostSettings::proxyHost() const
{
    return QString(m_configGroup.readEntry("proxyHost", Settings::proxyHost()));
}
void RdpHostSettings::setProxyHost(const QString &value)
{
    m_configGroup.writeEntry("proxyHost", value);
}

QUrl RdpHostSettings::parseServerAddress(const QString &address)
{
    const QUrl url = QUrl::fromUserInput(address);
    return url.host().isEmpty() || url.port() == 0 ? QUrl() : url;
}

// Gateway settings
bool RdpHostSettings::useGateway() const
{
    return m_configGroup.readEntry("useGateway", Settings::useGateway()) && !gatewayServer().trimmed().isEmpty();
}
void RdpHostSettings::setUseGateway(bool value)
{
    m_configGroup.writeEntry("useGateway", value);
}

RdpHostSettings::GatewayTransportType RdpHostSettings::gatewayTransportType() const
{
    return GatewayTransportType(m_configGroup.readEntry("gatewayTransportType", int(Settings::gatewayTransportType())));
}
void RdpHostSettings::setGatewayTransportType(RdpHostSettings::GatewayTransportType value)
{
    m_configGroup.writeEntry("gatewayTransportType", int(value));
}

QString RdpHostSettings::gatewayUsername() const
{
    return QString(m_configGroup.readEntry("gatewayUsername", Settings::gatewayUsername()));
}
void RdpHostSettings::setGatewayUsername(const QString &value)
{
    m_configGroup.writeEntry("gatewayUsername", value);
}

QString RdpHostSettings::gatewayPassword() const
{
    return QString(m_configGroup.readEntry("gatewayPassword", Settings::gatewayPassword()));
}
void RdpHostSettings::setGatewayPassword(const QString &value)
{
    m_configGroup.writeEntry("gatewayPassword", value);
}

QString RdpHostSettings::gatewayServer() const
{
    return QString(m_configGroup.readEntry("gatewayServer", Settings::gatewayServer()));
}
void RdpHostSettings::setGatewayServer(const QString &value)
{
    m_configGroup.writeEntry("gatewayServer", value);
}

QString RdpHostSettings::gatewayDomain() const
{
    return QString(m_configGroup.readEntry("gatewayDomain", Settings::gatewayDomain()));
}
void RdpHostSettings::setGatewayDomain(const QString &value)
{
    m_configGroup.writeEntry("gatewayDomain", value);
}

QString RdpHostSettings::smartcardName() const
{
    return QString(m_configGroup.readEntry("smartcardName", Settings::smartcardName()));
}
void RdpHostSettings::setSmartcardName(const QString &value)
{
    m_configGroup.writeEntry("smartcardName", value);
}

bool RdpHostSettings::sharePrinters() const
{
    return m_configGroup.readEntry("sharePrinters", Settings::sharePrinters());
}
void RdpHostSettings::setSharePrinters(bool enabled)
{
    m_configGroup.writeEntry("sharePrinters", enabled);
}

bool RdpHostSettings::securityNLA() const
{
    return m_configGroup.readEntry("securityNLA", Settings::securityNLA());
}
void RdpHostSettings::setSecurityNLA(bool enabled)
{
    m_configGroup.writeEntry("securityNLA", enabled);
}
bool RdpHostSettings::securityTLS() const
{
    return m_configGroup.readEntry("securityTLS", Settings::securityTLS());
}
void RdpHostSettings::setSecurityTLS(bool enabled)
{
    m_configGroup.writeEntry("securityTLS", enabled);
}
bool RdpHostSettings::securityRDP() const
{
    return m_configGroup.readEntry("securityRDP", Settings::securityRDP());
}
void RdpHostSettings::setSecurityRDP(bool enabled)
{
    m_configGroup.writeEntry("securityRDP", enabled);
}
bool RdpHostSettings::securityEXT() const
{
    return m_configGroup.readEntry("securityEXT", Settings::securityEXT());
}
void RdpHostSettings::setSecurityEXT(bool enabled)
{
    m_configGroup.writeEntry("securityEXT", enabled);
}

QString RdpHostSettings::authPkgList() const
{
    // FreeRDP semantics: packages are available unless explicitly denied
    // with a "!" prefix, so only the unchecked ones need to be written out.
    QStringList denied;
    if (!authPkgKerberos()) {
        denied << QStringLiteral("!kerberos");
    }
    if (!authPkgNtlm()) {
        denied << QStringLiteral("!ntlm");
    }
    if (!authPkgU2u()) {
        denied << QStringLiteral("!u2u");
    }
    return denied.join(QLatin1Char(','));
}

bool RdpHostSettings::useDefaultKerberosRealm() const
{
    return m_configGroup.readEntry("useDefaultKerberosRealm", Settings::useDefaultKerberosRealm());
}

void RdpHostSettings::setUseDefaultKerberosRealm(bool enabled)
{
    m_configGroup.writeEntry("useDefaultKerberosRealm", enabled);
}

bool RdpHostSettings::authPkgKerberos() const
{
    return m_configGroup.readEntry("authPkgKerberos", Settings::authPkgKerberos());
}
void RdpHostSettings::setAuthPkgKerberos(bool enabled)
{
    m_configGroup.writeEntry("authPkgKerberos", enabled);
}

bool RdpHostSettings::authPkgNtlm() const
{
    return m_configGroup.readEntry("authPkgNtlm", Settings::authPkgNtlm());
}
void RdpHostSettings::setAuthPkgNtlm(bool enabled)
{
    m_configGroup.writeEntry("authPkgNtlm", enabled);
}

bool RdpHostSettings::authPkgU2u() const
{
    return m_configGroup.readEntry("authPkgU2u", Settings::authPkgU2u());
}
void RdpHostSettings::setAuthPkgU2u(bool enabled)
{
    m_configGroup.writeEntry("authPkgU2u", enabled);
}

RdpHostSettings::DesktopScaleFactor RdpHostSettings::desktopScaleFactor() const
{
    return DesktopScaleFactor(m_configGroup.readEntry("desktopScaleFactor", Settings::desktopScaleFactor()));
}
void RdpHostSettings::setDesktopScaleFactor(DesktopScaleFactor value)
{
    m_configGroup.writeEntry("desktopScaleFactor", int(value));
}
int RdpHostSettings::desktopScaleFactorCustom() const
{
    return m_configGroup.readEntry("desktopScaleFactorCustom", Settings::desktopScaleFactorCustom());
}
void RdpHostSettings::setDesktopScaleFactorCustom(int value)
{
    m_configGroup.writeEntry("desktopScaleFactorCustom", value);
}
RdpHostSettings::DeviceScaleFactor RdpHostSettings::deviceScaleFactor() const
{
    return DeviceScaleFactor(m_configGroup.readEntry("deviceScaleFactor", Settings::deviceScaleFactor()));
}
void RdpHostSettings::setDeviceScaleFactor(DeviceScaleFactor value)
{
    m_configGroup.writeEntry("deviceScaleFactor", int(value));
}

RdpHostSettings::CursorScaleFactor RdpHostSettings::cursorScaleFactor() const
{
    return CursorScaleFactor(m_configGroup.readEntry("cursorScaleFactor", Settings::cursorScaleFactor()));
}
void RdpHostSettings::setCursorScaleFactor(CursorScaleFactor value)
{
    m_configGroup.writeEntry("cursorScaleFactor", int(value));
}

int RdpHostSettings::cursorScaleFactorCustom() const
{
    return m_configGroup.readEntry("cursorScaleFactorCustom", Settings::cursorScaleFactorCustom());
}
void RdpHostSettings::setCursorScaleFactorCustom(int value)
{
    m_configGroup.writeEntry("cursorScaleFactorCustom", value);
}
