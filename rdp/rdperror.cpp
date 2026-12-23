/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "rdperror.h"

#include "krdc_debug.h"
#include "rdphostsettings.h"

#include <KLocalizedString>

#include <freerdp/freerdp.h>

// Errors of RD Gateway servers, which FreeRDP passes on but has no public names for.
static constexpr unsigned int GatewayNapAccessDenied = 0x800759DB;
static constexpr unsigned int GatewayRapAccessDenied = 0x800759DA;
static constexpr unsigned int GatewayTargetConnectFailed = 0x800759DD;

using Stage = ConnectionError::Stage;

bool RdpError::isLoginRejected(unsigned int error)
{
    switch (error) {
    case FREERDP_ERROR_AUTHENTICATION_FAILED:
    case FREERDP_ERROR_CONNECT_LOGON_FAILURE:
    case FREERDP_ERROR_CONNECT_WRONG_PASSWORD:
    case FREERDP_ERROR_CONNECT_NO_OR_MISSING_CREDENTIALS:
        return true;
    default:
        return false;
    }
}

bool RdpError::isAccountRefused(unsigned int error)
{
    switch (error) {
    case FREERDP_ERROR_CONNECT_ACCOUNT_LOCKED_OUT:
    case FREERDP_ERROR_CONNECT_ACCOUNT_EXPIRED:
    case FREERDP_ERROR_CONNECT_ACCOUNT_DISABLED:
    case FREERDP_ERROR_CONNECT_ACCOUNT_RESTRICTION:
    case FREERDP_ERROR_CONNECT_LOGON_TYPE_NOT_GRANTED:
    case FREERDP_ERROR_CONNECT_ACCESS_DENIED:
    case FREERDP_ERROR_CONNECT_CLIENT_REVOKED:
    case FREERDP_ERROR_INSUFFICIENT_PRIVILEGES:
    case FREERDP_ERROR_SERVER_INSUFFICIENT_PRIVILEGES:
        return true;
    default:
        return false;
    }
}

static ConnectionError accessDenied(const QString &message, const QStringList &steps, const QString &details)
{
    ConnectionError report = ConnectionError::create(Stage::Authentication, message, details);
    report.title = i18nc("@title connection error", "Access denied");
    report.steps = steps;
    return report;
}

static ConnectionError connectionLost(const QString &details)
{
    return ConnectionError::create(Stage::ConnectionLost, QString(), details);
}

// Ended on purpose: reconnecting automatically could take the session from someone else.
static ConnectionError sessionEnded(const QString &message, const QStringList &steps, const QString &details)
{
    ConnectionError report = ConnectionError::create(Stage::SessionEnded, message, details);
    report.steps = steps;
    report.transient = false;
    return report;
}

static ConnectionError loginRejected(const QString &user, const RdpHostSettings &settings, const QString &details)
{
    ConnectionError report = ConnectionError::create(Stage::Authentication,
                                                     user.isEmpty() ? QString() : i18nc("@label", "The credentials for “%1” were not accepted.", user),
                                                     details);
    if (settings.useGateway() && !settings.gatewayServer().isEmpty()) {
        report.steps << i18nc("@info", "Check the RD Gateway credentials in the host settings.");
    }
    return report;
}

static ConnectionError accountRefused(const QString &user, const RdpHostSettings &settings, const QString &details)
{
    QString message;
    if (settings.useGateway()) {
        // The gateway reports a refused login the same way, and its account can be a different one.
        message = i18nc("@label", "The gateway or the remote computer refused this login.");
    } else if (user.isEmpty()) {
        message = i18nc("@label", "This account may not log in remotely.");
    } else {
        message = i18nc("@label", "“%1” may not log in remotely.", user);
    }
    return accessDenied(
        message,
        {
            i18nc("@info", "Check whether the account is locked, disabled or expired."),
            i18nc("@info",
                  "Ask the administrator of the remote computer to add the account to the Remote Desktop Users group, or log in with a different account."),
        },
        details);
}

static ConnectionError securityFailed(const QString &message, const RdpHostSettings &settings, const QString &details)
{
    ConnectionError report = ConnectionError::create(Stage::Security, message, details);
    if (!settings.authPkgNtlm()) {
        report.steps.prepend(i18nc("@info", "NTLM is turned off for this host. Turn it on in the host settings unless the domain controller can be reached."));
    }
    if (settings.tlsSecLevel() != RdpHostSettings::TlsSecLevel::Any) {
        report.steps.prepend(i18nc("@info", "Set the TLS security level in the host settings to “Any”. The server may not support the level selected."));
    }
    return report;
}

static ConnectionError addGatewayStep(ConnectionError report, const RdpHostSettings &settings)
{
    if (settings.useGateway() && !settings.gatewayServer().isEmpty()) {
        report.steps << i18nc("@info",
                              "Check the RD Gateway settings for this host. The gateway “%1” may be unreachable or reject the connection.",
                              settings.gatewayServer());
    }
    return report;
}

ConnectionError
RdpError::describe(unsigned int error, ConnectionError::Stage currentStage, const QString &user, const QString &host, const RdpHostSettings &settings)
{
    const QString details = QStringLiteral("%1 (0x%2): %3")
                                .arg(QString::fromUtf8(freerdp_get_last_error_name(error)))
                                .arg(error, 8, 16, QLatin1Char('0'))
                                .arg(QString::fromUtf8(freerdp_get_last_error_string(error)));
    const bool connected = currentStage == Stage::ConnectionLost;

    if (isLoginRejected(error)) {
        return loginRejected(user, settings, details);
    }
    if (isAccountRefused(error)) {
        return accountRefused(user, settings, details);
    }

    switch (error) {
    case FREERDP_ERROR_CONNECT_PASSWORD_EXPIRED:
    case FREERDP_ERROR_CONNECT_PASSWORD_CERTAINLY_EXPIRED:
    case FREERDP_ERROR_CONNECT_PASSWORD_MUST_CHANGE:
    case FREERDP_ERROR_SERVER_FRESH_CREDENTIALS_REQUIRED: {
        ConnectionError report =
            ConnectionError::create(Stage::Authentication, i18nc("@label", "The password must be changed before it can be used to log in remotely."), details);
        report.title = i18nc("@title connection error", "Password expired");
        report.steps = {i18nc("@info", "Change the password by logging in locally on the remote computer, or ask its administrator to reset it.")};
        report.actions = ConnectionError::Retry;
        return report;
    }
    case FREERDP_ERROR_CONNECT_KDC_UNREACHABLE: {
        ConnectionError report =
            ConnectionError::create(Stage::Authentication, i18nc("@label", "The Kerberos domain controller could not be reached."), details);
        report.steps = {
            i18nc("@info", "Check the domain you entered when logging in."),
            i18nc("@info", "Connect to the network or VPN of the domain."),
        };
        return report;
    }
    case GatewayRapAccessDenied:
        return accessDenied(i18nc("@label", "The gateway does not allow this account to connect to “%1”.", host),
                            {
                                i18nc("@info", "Try the full name of the computer. The gateway may only know it by that name."),
                                i18nc("@info", "Ask the administrator of the gateway to allow this account and computer in its resource authorization policy."),
                            },
                            details);
    case GatewayNapAccessDenied:
        return accessDenied(i18nc("@label", "The gateway does not allow this device to connect."),
                            {i18nc("@info", "Ask the administrator of the gateway to check its connection authorization policy.")},
                            details);
    case GatewayTargetConnectFailed: {
        ConnectionError report = ConnectionError::create(Stage::Network, i18nc("@label", "The gateway could not reach “%1”.", host), details);
        report.steps = {i18nc("@info", "Make sure the remote computer is running, and that the gateway can reach it by this name.")};
        return report;
    }
    case FREERDP_ERROR_DNS_ERROR:
    case FREERDP_ERROR_DNS_NAME_NOT_FOUND:
        return ConnectionError::create(Stage::NameResolution, i18nc("@label", "No IP address was found for this name."), details);
    case FREERDP_ERROR_CONNECT_FAILED: // refused, timed out or unreachable
        return addGatewayStep(connected ? connectionLost(details) : ConnectionError::networkFailure(ConnectionError::NetworkFailure::Unknown, details),
                              settings);
    case FREERDP_ERROR_CONNECT_TRANSPORT_FAILED:
    case FREERDP_ERROR_MCS_CONNECT_INITIAL_ERROR: // opened, then dropped by the server during the handshake
        return addGatewayStep(connected ? connectionLost(details) : ConnectionError::serverClosedDuringSetup(details), settings);
    case FREERDP_ERROR_TLS_CONNECT_FAILED:
    case FREERDP_ERROR_SECURITY_NEGO_CONNECT_FAILED:
        if (connected) {
            return connectionLost(details);
        }
        // Logging in to a gateway fails with the same error, for example without a domain controller.
        return securityFailed(settings.useGateway()
                                  ? i18nc("@label", "Logging in to the gateway failed, or the server and KRDC could not agree on a security protocol.")
                                  : i18nc("@label", "The server and KRDC could not agree on a security protocol."),
                              settings,
                              details);
#ifdef FREERDP_ERROR_CONNECT_HYBRID_REQUIRED_BY_SERVER // FreeRDP >= 3.31
    case FREERDP_ERROR_CONNECT_HYBRID_REQUIRED_BY_SERVER: {
        if (connected) {
            return connectionLost(details);
        }
        ConnectionError report = securityFailed(i18nc("@label", "The server requires Network Level Authentication (NLA)."), settings, details);
        report.steps.prepend(i18nc("@info", "Enable NLA in the security settings for this host."));
        return report;
    }
#endif
    case FREERDP_ERROR_CONNECT_ACTIVATION_TIMEOUT:
    case FREERDP_ERROR_CONNECT_TARGET_BOOTING:
    case FREERDP_ERROR_LOGON_TIMEOUT: {
        ConnectionError report =
            ConnectionError::create(Stage::Session, i18nc("@label", "The remote computer did not finish starting the session in time."), details);
        report.steps = {i18nc("@info", "The remote computer may still be starting up or be under heavy load. Wait a minute, then connect again.")};
        report.actions = ConnectionError::Retry;
        report.transient = true;
        return report;
    }
    case FREERDP_ERROR_SERVER_DENIED_CONNECTION: {
        ConnectionError report =
            ConnectionError::create(Stage::Session, i18nc("@label", "It accepted the connection, then refused to start a session."), details);
        report.title = i18nc("@title connection error", "Session refused");
        return report;
    }
    case FREERDP_ERROR_PRE_CONNECT_FAILED:
    case FREERDP_ERROR_POST_CONNECT_FAILED:
        return ConnectionError::create(Stage::Session, i18nc("@label", "The server did not accept the options selected for this host."), details);
    case FREERDP_ERROR_RPC_INITIATED_DISCONNECT:
        return sessionEnded(i18nc("@label", "An administrator or another program disconnected this session."), {}, details);
    case FREERDP_ERROR_RPC_INITIATED_LOGOFF:
        return sessionEnded(i18nc("@label", "An administrator signed this session out."), {}, details);
    case FREERDP_ERROR_RPC_INITIATED_DISCONNECT_BY_USER:
        return sessionEnded(i18nc("@label", "The session was disconnected from the remote computer."), {}, details);
    case FREERDP_ERROR_DISCONNECTED_BY_OTHER_CONNECTION:
        return sessionEnded(i18nc("@label", "Disconnected because someone else connected to this session."),
                            {i18nc("@info", "Reconnect to take the session back. This disconnects the other user.")},
                            details);
    case FREERDP_ERROR_IDLE_TIMEOUT:
        return sessionEnded(i18nc("@label", "The session was closed after being idle for too long."),
                            {i18nc("@info", "Reconnect to continue. The idle time limit is set by the administrator of the server.")},
                            details);
    default:
        qCDebug(KRDC) << "Unhandled error" << error;
        return ConnectionError::create(currentStage, QString(), details);
    }
}
