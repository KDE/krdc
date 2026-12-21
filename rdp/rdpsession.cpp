/*
 * SPDX-FileCopyrightText: 2023 Arjen Hiemstra <ahiemstra@heimr.nl>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "rdpsession.h"
#include "rdpcliprdr.h"
#include "rdpdisp.h"
#include "rdpgraphics.h"
#include "rdphostpreferences.h"
#include "sharedfolderfield.h"
#include "smartcardreaderfield.h"
#ifdef HAVE_RDPDR_HOTPLUG
#include "rdpremovabledrives.h"
#endif

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include <QApplication>
#include <QDir>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QScreen>
#include <QThreadPool>

#ifdef HAVE_KRB5
#include <krb5.h>
#endif

#ifdef HAVE_KSCREEN
#include <KScreen/Config>
#include <KScreen/GetConfigOperation>
#include <KScreen/Output>
#endif

#include <freerdp/addin.h>
#include <freerdp/channels/rdpdr.h>
#include <freerdp/channels/rdpgfx.h>
#include <freerdp/client.h>
#include <freerdp/client/channels.h>
#include <freerdp/client/cmdline.h>
#include <freerdp/client/rdpgfx.h>
#include <freerdp/event.h>
#include <freerdp/gdi/gdi.h>
#include <freerdp/gdi/gfx.h>
#include <freerdp/input.h>
#include <freerdp/locale/keyboard.h>
#include <freerdp/utils/signal.h>
#include <winpr/string.h>
#include <winpr/synch.h>

#include "rdpview.h"

#include "krdc_debug.h"

namespace
{
struct LocalScreenGeometry {
    qsizetype id;
    QScreen *screen;
    QRect logicalRect;
    QRect rdpRect;
    qreal scale;
    bool placed = false;
};

QHash<QString, qreal> outputScaleFactors()
{
    QHash<QString, qreal> result;
#ifdef HAVE_KSCREEN
    KScreen::GetConfigOperation operation{KScreen::ConfigOperation::NoEDID};
    if (operation.exec()) {
        const auto config = operation.config();
        if (config) {
            for (const auto &output : config->outputs()) {
                if (output && output->isConnected() && output->isEnabled()) {
                    result.insert(output->name(), output->scale());
                }
            }
        }
    } else {
        qCWarning(KRDC) << "Unable to read output scale factors from KScreen:" << operation.errorString();
    }
#endif
    return result;
}

int intervalGap(int firstStart, int firstLength, int secondStart, int secondLength)
{
    return std::max(0, std::max(firstStart, secondStart) - std::min(firstStart + firstLength, secondStart + secondLength));
}

int alignedPosition(int logicalStart, int logicalLength, int rdpLength, const LocalScreenGeometry &reference, bool horizontal)
{
    const int referenceLogicalStart = horizontal ? reference.logicalRect.x() : reference.logicalRect.y();
    const int referenceLogicalLength = horizontal ? reference.logicalRect.width() : reference.logicalRect.height();
    const int referenceRdpStart = horizontal ? reference.rdpRect.x() : reference.rdpRect.y();
    const int referenceRdpLength = horizontal ? reference.rdpRect.width() : reference.rdpRect.height();

    if (logicalStart == referenceLogicalStart) {
        return referenceRdpStart;
    }
    if (logicalStart + logicalLength == referenceLogicalStart + referenceLogicalLength) {
        return referenceRdpStart + referenceRdpLength - rdpLength;
    }

    const qreal scale = referenceRdpLength / static_cast<qreal>(referenceLogicalLength);
    return referenceRdpStart + qRound((logicalStart - referenceLogicalStart) * scale);
}

void placeNextTo(LocalScreenGeometry &target, const LocalScreenGeometry &reference)
{
    const QRect &targetLogical = target.logicalRect;
    const QRect &referenceLogical = reference.logicalRect;

    if (targetLogical.x() >= referenceLogical.x() + referenceLogical.width()) {
        target.rdpRect.moveLeft(reference.rdpRect.x() + reference.rdpRect.width());
        target.rdpRect.moveTop(alignedPosition(targetLogical.y(), targetLogical.height(), target.rdpRect.height(), reference, false));
    } else if (targetLogical.x() + targetLogical.width() <= referenceLogical.x()) {
        target.rdpRect.moveLeft(reference.rdpRect.x() - target.rdpRect.width());
        target.rdpRect.moveTop(alignedPosition(targetLogical.y(), targetLogical.height(), target.rdpRect.height(), reference, false));
    } else if (targetLogical.y() >= referenceLogical.y() + referenceLogical.height()) {
        target.rdpRect.moveTop(reference.rdpRect.y() + reference.rdpRect.height());
        target.rdpRect.moveLeft(alignedPosition(targetLogical.x(), targetLogical.width(), target.rdpRect.width(), reference, true));
    } else {
        target.rdpRect.moveTop(reference.rdpRect.y() - target.rdpRect.height());
        target.rdpRect.moveLeft(alignedPosition(targetLogical.x(), targetLogical.width(), target.rdpRect.width(), reference, true));
    }

    target.placed = true;
}

std::vector<LocalScreenGeometry> rdpScreenLayout(const QList<QScreen *> &screens, const QHash<QString, qreal> &scaleFactors)
{
    std::vector<LocalScreenGeometry> result;
    result.reserve(screens.size());

    QRect unitedLogicalGeometry;
    for (qsizetype id = 0; id < screens.size(); ++id) {
        QScreen *screen = screens.at(id);
        const QRect logicalRect = screen->geometry();
        if (!unitedLogicalGeometry.isNull() && unitedLogicalGeometry.intersects(logicalRect)) {
            qCWarning(KRDC) << "Skipping mirrored screen:" << id << "/" << screens.size();
            continue;
        }
        unitedLogicalGeometry = unitedLogicalGeometry.united(logicalRect);

        // On fractional-scale Wayland, QScreen::devicePixelRatio() can describe
        // the integer HiDPI backing buffer rather than the configured output
        // scale. KScreen exposes the latter directly.
        const qreal scale = scaleFactors.value(screen->name(), screen->devicePixelRatio());
        const QSize rdpSize{qRound(logicalRect.width() * scale), qRound(logicalRect.height() * scale)};
        result.push_back({id, screen, logicalRect, QRect{QPoint{}, rdpSize}, scale, false});
    }

    auto primary = std::find_if(result.begin(), result.end(), [](const LocalScreenGeometry &geometry) {
        return geometry.screen == QGuiApplication::primaryScreen();
    });
    if (primary == result.end()) {
        return {};
    }

    primary->rdpRect.moveTopLeft(QPoint{});
    primary->placed = true;

    for (size_t placedCount = 1; placedCount < result.size(); ++placedCount) {
        LocalScreenGeometry *bestTarget = nullptr;
        const LocalScreenGeometry *bestReference = nullptr;
        int bestDistance = std::numeric_limits<int>::max();

        for (auto &target : result) {
            if (target.placed) {
                continue;
            }
            for (const auto &reference : result) {
                if (!reference.placed) {
                    continue;
                }
                const int distance = intervalGap(target.logicalRect.x(), target.logicalRect.width(), reference.logicalRect.x(), reference.logicalRect.width())
                    + intervalGap(target.logicalRect.y(), target.logicalRect.height(), reference.logicalRect.y(), reference.logicalRect.height());
                if (distance < bestDistance) {
                    bestDistance = distance;
                    bestTarget = &target;
                    bestReference = &reference;
                }
            }
        }

        if (!bestTarget || !bestReference) {
            return {};
        }
        placeNextTo(*bestTarget, *bestReference);
    }

    return result;
}
} // namespace

BOOL RdpSession::preConnect(freerdp *rdp)
{
    WINPR_ASSERT(rdp);
    auto ctx = rdp->context;
    WINPR_ASSERT(ctx);

    auto settings = ctx->settings;
    WINPR_ASSERT(settings);

    if (!freerdp_settings_set_uint32(settings, FreeRDP_OsMajorType, OSMAJORTYPE_UNIX)) {
        return false;
    }
    if (!freerdp_settings_set_uint32(settings, FreeRDP_OsMajorType, OSMINORTYPE_UNSPECIFIED)) {
        return false;
    }

    if (PubSub_SubscribeChannelInitialized(ctx->pubSub, channelInitialized) < 0) {
        return false;
    }
    if (PubSub_SubscribeChannelConnected(ctx->pubSub, channelConnected) < 0) {
        return false;
    }
    if (PubSub_SubscribeChannelDisconnected(ctx->pubSub, channelDisconnected) < 0) {
        return false;
    }

    return true;
}

BOOL RdpSession::postConnect(freerdp *rdp)
{
    WINPR_ASSERT(rdp);
    auto ctx = rdp->context;
    WINPR_ASSERT(ctx);

    auto rctx = reinterpret_cast<RdpContext *>(ctx);
    WINPR_ASSERT(rctx);

    auto session = rctx->session;
    WINPR_ASSERT(session);

    auto settings = ctx->settings;
    WINPR_ASSERT(settings);

    session->setState(State::Connected);

    auto &buffer = session->m_videoBuffer;
    buffer =
        QImage(freerdp_settings_get_uint32(settings, FreeRDP_DesktopWidth), freerdp_settings_get_uint32(settings, FreeRDP_DesktopHeight), QImage::Format_RGB32);

    if (!gdi_init_ex(rdp, PIXEL_FORMAT_BGRX32, buffer.bytesPerLine(), buffer.bits(), nullptr)) {
        qCWarning(KRDC) << "Could not initialize GDI subsystem";
        return false;
    }

    auto gdi = ctx->gdi;
    if (!gdi || gdi->width < 0 || gdi->height < 0) {
        return false;
    }

    session->m_size = QSize(gdi->width, gdi->height);
    Q_EMIT session->sizeChanged();

    ctx->update->EndPaint = endPaint;
    ctx->update->DesktopResize = resizeDisplay;
    ctx->update->PlaySound = playSound;

    session->m_graphics = std::make_unique<RdpGraphics>(ctx->graphics);

    return true;
}

void RdpSession::postDisconnect(freerdp *rdp)
{
    WINPR_ASSERT(rdp);
    auto ctx = rdp->context;
    WINPR_ASSERT(ctx);

    auto session = reinterpret_cast<RdpContext *>(ctx)->session;
    WINPR_ASSERT(session);

    // Before Closed, so the error reaches the view while its tab exists.
    session->emitErrorMessage();
    session->setState(State::Closed);
    gdi_free(rdp);

    if (session->m_graphics) {
        session->m_graphics.reset(nullptr);
    }
}

void RdpSession::postFinalDisconnect(freerdp *)
{
}

static bool hasKerberosRealmMapping(const QString &domain)
{
#ifdef HAVE_KRB5
    krb5_context context = nullptr;
    if (krb5_init_context(&context) != 0) {
        return false;
    }

    // An empty referral realm means there is no mapping. Do not ask for the
    // fallback realm: that can be an unrelated default from the sample krb5.conf.
    char **realms = nullptr;
    const bool mapped = krb5_get_host_realm(context, domain.toUtf8().constData(), &realms) == 0 && realms && realms[0] && realms[0][0];
    if (realms) {
        krb5_free_host_realm(context, realms);
    }
    krb5_free_context(context);
    return mapped;
#else
    Q_UNUSED(domain);
    return false;
#endif
}

static bool useSignInName(QString &user, QString &domain, bool useDefaultRealm)
{
    if (useDefaultRealm || domain == QLatin1String(".") || !domain.contains(QLatin1Char('.')) || user.isEmpty() || user.contains(QLatin1Char('@'))
        || user.contains(QLatin1Char('\\')) || hasKerberosRealmMapping(domain)) {
        return false;
    }

    // Without an explicit realm, FreeRDP can send the identity to an unrelated
    // default realm. A sign-in name confines Kerberos to the supplied domain.
    user += QLatin1Char('@') + domain;
    domain.clear();
    return true;
}

BOOL RdpSession::authenticateEx(freerdp *instance, char **username, char **password, char **domain, rdp_auth_reason reason)
{
    auto session = reinterpret_cast<RdpContext *>(instance->context)->session;

    // Without a gateway user name, the gateway uses the same login as the remote computer.
    const bool gateway = reason == GW_AUTH_HTTP || reason == GW_AUTH_RDG || reason == GW_AUTH_RPC;
    const bool authenticated =
        gateway && *username && **username ? session->onAuthenticateGateway(username, password, domain) : session->onAuthenticate(username, password, domain);
    if (!authenticated) {
        return false;
    }

    QString user = QString::fromUtf8(*username);
    QString userDomain = QString::fromUtf8(*domain);
    if (useSignInName(user, userDomain, session->m_useDefaultKerberosRealm)) {
        free(*username);
        *username = _strdup(user.toUtf8().constData());
        free(*domain);
        *domain = nullptr;
    }
    return true;
}

DWORD RdpSession::verifyChangedCertificateEx(freerdp *rdp,
                                             const char *host,
                                             UINT16 port,
                                             const char *common_name,
                                             const char *subject,
                                             const char *issuer,
                                             const char *new_fingerprint,
                                             const char *old_subject,
                                             const char *old_issuer,
                                             const char *old_fingerprint,
                                             DWORD flags)
{
    auto session = reinterpret_cast<RdpContext *>(rdp->context)->session;

    // TODO: Update use or replace by whole custom cert handling
    // TODO: This reuses FreeRDP internal certificate store
    // TODO: Use VerifyX509Certificate for that and store the certificates with KRDC data

    Certificate oldCertificate;
    oldCertificate.host = QString::fromUtf8(host);
    oldCertificate.port = port;
    oldCertificate.commonName = QString::fromUtf8(common_name);
    oldCertificate.subject = QString::fromUtf8(old_subject);
    oldCertificate.issuer = QString::fromUtf8(old_issuer);
    oldCertificate.fingerprint = QString::fromUtf8(old_fingerprint);
    oldCertificate.flags = flags;

    Certificate newCertificate;
    newCertificate.host = oldCertificate.host;
    newCertificate.port = oldCertificate.port;
    newCertificate.commonName = oldCertificate.commonName;
    newCertificate.subject = QString::fromUtf8(subject);
    newCertificate.issuer = QString::fromUtf8(issuer);
    newCertificate.fingerprint = QString::fromUtf8(new_fingerprint);
    newCertificate.flags = flags;

    Q_EMIT session->onVerifyChangedCertificate(oldCertificate.toString(), newCertificate.toString(), flags & VERIFY_CERT_FLAG_GATEWAY);
    return session->waitForCertificateResult();
}

DWORD RdpSession::verifyCertificateEx(freerdp *rdp,
                                      const char *host,
                                      UINT16 port,
                                      const char *common_name,
                                      const char *subject,
                                      const char *issuer,
                                      const char *fingerprint,
                                      DWORD flags)
{
    auto session = reinterpret_cast<RdpContext *>(rdp->context)->session;

    // TODO: Update use or replace by whole custom cert handling
    // TODO: This reuses FreeRDP internal certificate store
    // TODO: Use VerifyX509Certificate for that and store the certificates with KRDC data

    Certificate certificate;
    certificate.host = QString::fromUtf8(host);
    certificate.port = port;
    certificate.commonName = QString::fromUtf8(common_name);
    certificate.subject = QString::fromUtf8(subject);
    certificate.issuer = QString::fromUtf8(issuer);
    certificate.fingerprint = QString::fromUtf8(fingerprint);
    certificate.flags = flags;

    Q_EMIT session->onVerifyCertificate(certificate.toString(), flags & VERIFY_CERT_FLAG_GATEWAY);
    return session->waitForCertificateResult();
}

int RdpSession::logonErrorInfo(freerdp *rdp, UINT32 data, UINT32 type)
{
    auto session = reinterpret_cast<RdpContext *>(rdp->context)->session;
    auto dataString = QString::fromUtf8(freerdp_get_logon_error_info_data(data));
    auto typeString = QString::fromUtf8(freerdp_get_logon_error_info_type(type));

    if (!rdp || !rdp->context)
        return -1;

    qCDebug(KRDC) << "Logon Error" << typeString << dataString;
    switch (type) {
    case LOGON_MSG_SESSION_CONTINUE:
    case LOGON_MSG_BUMP_OPTIONS:
    case LOGON_MSG_RECONNECT_OPTIONS:
    case LOGON_MSG_SESSION_BUSY_OPTIONS:
    case LOGON_MSG_DISCONNECT_REFUSED:
    case LOGON_MSG_NO_PERMISSION:
        // Allow the user to interact with the remote Winlogon screen.
        return 0;
    case LOGON_MSG_SESSION_TERMINATE:
    case ERROR_CODE_ACCESS_DENIED:
    default:
        Q_EMIT session->onLogonError(typeString + QStringLiteral(" ") + dataString);
        return 1;
    }
}

BOOL RdpSession::presentGatewayMessage(freerdp *instance, UINT32 type, BOOL isDisplayMandatory, BOOL isConsentMandatory, size_t length, const WCHAR *message)
{
    Q_UNUSED(instance);
    Q_UNUSED(type);
    Q_UNUSED(isDisplayMandatory);
    Q_UNUSED(isConsentMandatory);
    Q_UNUSED(length);
    Q_UNUSED(message);
    // TODO: Implement
    // TODO: run on UI thread
    // TODO: Block, wait for result
    return false;
}

BOOL RdpSession::chooseSmartcard(freerdp *instance, SmartcardCertInfo **cert_list, DWORD count, DWORD *choice, BOOL gateway)
{
    Q_UNUSED(instance);
    Q_UNUSED(cert_list);
    Q_UNUSED(count);
    Q_UNUSED(choice);
    Q_UNUSED(gateway);
    // TODO: Implement
    // TODO: Move this to UI thread
    // TODO: Block for result as this might be just a informative message
    return false;
}

SSIZE_T RdpSession::retryDialog(freerdp *instance, const char *what, size_t current, void *userarg)
{
    Q_UNUSED(instance);
    Q_UNUSED(what);
    Q_UNUSED(current);
    Q_UNUSED(userarg);
    // TODO: Implement
    // TODO: Move this to UI thread
    // TODO: Block for result as this might be just a informative message
    return -1;
}

BOOL RdpSession::clientGlobalInit()
{
#if defined(_WIN32)
    WSADATA wsaData = {0};
    const DWORD wVersionRequested = MAKEWORD(1, 1);
    const int rc = WSAStartup(wVersionRequested, &wsaData);
    if (rc != 0) {
        WLog_ERR(SDL_TAG, "WSAStartup failed with %s [%d]", gai_strerrorA(rc), rc);
        return false;
    }
#endif

    return true;
}

void RdpSession::clientGlobalUninit()
{
#if defined(_WIN32)
    WSACleanup();
#endif
}

BOOL RdpSession::clientContextNew(freerdp *instance, rdpContext *context)
{
    if (!instance || !context)
        return false;

    instance->PreConnect = preConnect;
    instance->PostConnect = postConnect;
    instance->PostDisconnect = postDisconnect;
    instance->PostFinalDisconnect = postFinalDisconnect;
    instance->AuthenticateEx = authenticateEx;
    instance->VerifyCertificateEx = verifyCertificateEx;
    instance->VerifyChangedCertificateEx = verifyChangedCertificateEx;
    instance->LogonErrorInfo = logonErrorInfo;
    instance->PresentGatewayMessage = presentGatewayMessage;
    instance->ChooseSmartcard = chooseSmartcard;
    instance->RetryDialog = retryDialog;
    // TODO
    // instance->GetAccessToken = RdpAADView::getAccessToken;

    return true;
}

void RdpSession::clientContextFree(freerdp *instance, rdpContext *context)
{
    Q_UNUSED(instance);
    auto ctx = reinterpret_cast<RdpContext *>(context);
    if (!ctx)
        return;
    ctx->session = nullptr;
}

// RD Gateway listens on HTTPS unless its address says otherwise.
static constexpr int DefaultGatewayPort = 443;

int RdpSession::clientContextStart(rdpContext *context)
{
    auto kcontext = reinterpret_cast<RdpContext *>(context);
    WINPR_ASSERT(kcontext);

    auto session = kcontext->session;
    WINPR_ASSERT(session);

    auto settings = context->settings;
    WINPR_ASSERT(settings);

    session->setState(State::Starting);

    qCDebug(KRDC) << "Starting RDP session";

    auto preferences = session->m_preferences;

    session->m_monitors.clear();

    if (!freerdp_settings_set_string(settings, FreeRDP_ServerHostname, session->m_host.toUtf8().data())) {
        return -1;
    }
    if (!freerdp_settings_set_uint32(settings, FreeRDP_ServerPort, session->m_port)) {
        return -1;
    }

    if (preferences->resolution() == RdpHostPreferences::Resolution::AllScreens) {
        if (initializeMultiMonitor(settings, session)) {
            return -1;
        }
    } else {
        if (initializeSingleMonitor(settings, session)) {
            return -1;
        }
    }

    switch (preferences->colorDepth()) {
    case RdpHostPreferences::ColorDepth::Auto:
    case RdpHostPreferences::ColorDepth::Depth32:
        if (!freerdp_settings_set_uint32(settings, FreeRDP_ColorDepth, 32)) {
            return -1;
        }
        break;
    case RdpHostPreferences::ColorDepth::Depth24:
        if (!freerdp_settings_set_uint32(settings, FreeRDP_ColorDepth, 24)) {
            return -1;
        }
        break;
    case RdpHostPreferences::ColorDepth::Depth16:
        if (!freerdp_settings_set_uint32(settings, FreeRDP_ColorDepth, 16)) {
            return -1;
        }
        break;
    case RdpHostPreferences::ColorDepth::Depth8:
        if (!freerdp_settings_set_uint32(settings, FreeRDP_ColorDepth, 8)) {
            return -1;
        }
    }

    switch (preferences->acceleration()) {
    case RdpHostPreferences::Acceleration::ForceGraphicsPipeline:
        if (!freerdp_settings_set_bool(settings, FreeRDP_SupportGraphicsPipeline, true)) {
            return -1;
        }
        if (!freerdp_settings_set_bool(settings, FreeRDP_GfxAVC444, true)) {
            return -1;
        }
        if (!freerdp_settings_set_bool(settings, FreeRDP_GfxAVC444v2, true)) {
            return -1;
        }
        if (!freerdp_settings_set_bool(settings, FreeRDP_GfxH264, true)) {
            return -1;
        }
        if (!freerdp_settings_set_bool(settings, FreeRDP_RemoteFxCodec, false)) {
            return -1;
        }
        if (!freerdp_settings_set_uint32(settings, FreeRDP_ColorDepth, 32)) {
            return -1;
        }
        break;
    case RdpHostPreferences::Acceleration::ForceRemoteFx:
        if (!freerdp_settings_set_bool(settings, FreeRDP_SupportGraphicsPipeline, false)) {
            return -1;
        }
        if (!freerdp_settings_set_bool(settings, FreeRDP_GfxAVC444, false)) {
            return -1;
        }
        if (!freerdp_settings_set_bool(settings, FreeRDP_GfxAVC444v2, false)) {
            return -1;
        }
        if (!freerdp_settings_set_bool(settings, FreeRDP_GfxH264, false)) {
            return -1;
        }
        if (!freerdp_settings_set_bool(settings, FreeRDP_RemoteFxCodec, true)) {
            return -1;
        }
        if (!freerdp_settings_set_uint32(settings, FreeRDP_ColorDepth, 32)) {
            return -1;
        }
        break;
    case RdpHostPreferences::Acceleration::Disabled:
        if (!freerdp_settings_set_bool(settings, FreeRDP_SupportGraphicsPipeline, false)) {
            return -1;
        }
        if (!freerdp_settings_set_bool(settings, FreeRDP_GfxAVC444, false)) {
            return -1;
        }
        if (!freerdp_settings_set_bool(settings, FreeRDP_GfxAVC444v2, false)) {
            return -1;
        }
        if (!freerdp_settings_set_bool(settings, FreeRDP_GfxH264, false)) {
            return -1;
        }
        if (!freerdp_settings_set_bool(settings, FreeRDP_RemoteFxCodec, false)) {
            return -1;
        }
        break;
    case RdpHostPreferences::Acceleration::Auto:
        if (!freerdp_settings_set_bool(settings, FreeRDP_SupportGraphicsPipeline, true)) {
            return -1;
        }
        if (!freerdp_settings_set_bool(settings, FreeRDP_GfxAVC444, true)) {
            return -1;
        }
        if (!freerdp_settings_set_bool(settings, FreeRDP_GfxAVC444v2, true)) {
            return -1;
        }
        if (!freerdp_settings_set_bool(settings, FreeRDP_GfxH264, true)) {
            return -1;
        }
        if (!freerdp_settings_set_bool(settings, FreeRDP_RemoteFxCodec, true)) {
            return -1;
        }
        if (!freerdp_settings_set_uint32(settings, FreeRDP_ColorDepth, 32)) {
            return -1;
        }
        break;
    }

    if (!freerdp_settings_set_bool(settings, FreeRDP_FastPathOutput, true)) {
        return -1;
    }
    if (!freerdp_settings_set_bool(settings, FreeRDP_FastPathInput, true)) {
        return -1;
    }
    if (!freerdp_settings_set_bool(settings, FreeRDP_FrameMarkerCommandEnabled, true)) {
        return -1;
    }
    if (!freerdp_settings_set_bool(settings, FreeRDP_SupportDynamicChannels, true)) {
        return -1;
    }
    // Some servers send device requests for unknown IDs, which would otherwise end the session
    if (!freerdp_settings_set_bool(settings, FreeRDP_IgnoreInvalidDevices, true)) {
        return -1;
    }

    switch (preferences->sound()) {
    case RdpHostPreferences::Sound::Local:
        if (!freerdp_settings_set_bool(settings, FreeRDP_AudioPlayback, true)) {
            return -1;
        }
        if (!freerdp_settings_set_bool(settings, FreeRDP_AudioCapture, true)) {
            return -1;
        }
        break;
    case RdpHostPreferences::Sound::Remote:
        if (!freerdp_settings_set_bool(settings, FreeRDP_RemoteConsoleAudio, true)) {
            return -1;
        }
        break;
    case RdpHostPreferences::Sound::Disabled:
        if (!freerdp_settings_set_bool(settings, FreeRDP_AudioPlayback, false)) {
            return -1;
        }
        if (!freerdp_settings_set_bool(settings, FreeRDP_AudioCapture, false)) {
            return -1;
        }
        break;
    }

    const QString sharedFolder = preferences->shareMedia();
#ifdef HAVE_RDPDR_HOTPLUG
    session->m_removableDrives.reset();
#endif
    if (sharedFolder == SharedFolderField::RemovableDrives) {
#ifdef HAVE_RDPDR_HOTPLUG
        // "*" makes FreeRDP check for drives when connecting and then every second, but on its own
        // it takes every mount below /media, /mnt and the like, network shares included.
        // channelInitialized() lets m_removableDrives do the check instead.
        session->m_removableDrives = std::make_unique<RdpRemovableDrives>();
        const char *params[2] = {"drive", "*"};
        freerdp_client_add_device_channel(settings, 2, params);
#else
        qCWarning(KRDC) << "Sharing removable drives needs FreeRDP 3.16 or later and Solid";
#endif
    } else if (QDir::isAbsolutePath(sharedFolder)) {
        QByteArray name = "drive";
        QByteArray value = sharedFolder.toUtf8();
        // Without a name, FreeRDP names a folder after its whole path, as in "_home_user_share".
        QByteArray driveName = QDir(sharedFolder).dirName().toUtf8();
        if (driveName.isEmpty()) {
            const char *params[2] = {name.data(), value.data()};
            freerdp_client_add_device_channel(settings, 2, params);
        } else {
            const char *params[3] = {name.data(), driveName.data(), value.data()};
            freerdp_client_add_device_channel(settings, 3, params);
        }
    } else if (!sharedFolder.isEmpty()) {
        qCWarning(KRDC) << "Not sharing" << sharedFolder << "as it is not the path of a folder";
    }

    const QString smartcard = preferences->smartcardName();
    if (!smartcard.isEmpty()) {
        QByteArray name = "smartcard";
        QByteArray value = smartcard.toLocal8Bit();
        const char *params[2] = {name.data(), value.data()};
        if (!freerdp_client_add_device_channel(settings, smartcard == SmartcardReaderField::AllReaders ? 1 : 2, params)) {
            return -1;
        }
    }

    const auto keyboardLayout = preferences->rdpKeyboardLayout();
    session->m_sendsText = keyboardLayout.sendText;
    if (!freerdp_settings_set_uint32(settings, FreeRDP_KeyboardLayout, keyboardLayout.id)) {
        return -1;
    }

    switch (preferences->tlsSecLevel()) {
    case RdpHostPreferences::TlsSecLevel::Bit80:
        if (!freerdp_settings_set_uint32(settings, FreeRDP_TlsSecLevel, 1)) {
            return -1;
        }
        break;
    case RdpHostPreferences::TlsSecLevel::Bit112:
        if (!freerdp_settings_set_uint32(settings, FreeRDP_TlsSecLevel, 2)) {
            return -1;
        }
        break;
    case RdpHostPreferences::TlsSecLevel::Bit128:
        if (!freerdp_settings_set_uint32(settings, FreeRDP_TlsSecLevel, 3)) {
            return -1;
        }
        break;
    case RdpHostPreferences::TlsSecLevel::Bit192:
        if (!freerdp_settings_set_uint32(settings, FreeRDP_TlsSecLevel, 4)) {
            return -1;
        }
        break;
    case RdpHostPreferences::TlsSecLevel::Bit256:
        if (!freerdp_settings_set_uint32(settings, FreeRDP_TlsSecLevel, 5)) {
            return -1;
        }
        break;
    case RdpHostPreferences::TlsSecLevel::Any:
    default:
        if (!freerdp_settings_set_uint32(settings, FreeRDP_TlsSecLevel, 0)) {
            return -1;
        }
        break;
    }

    if (!freerdp_settings_set_bool(settings, FreeRDP_NlaSecurity, preferences->securityNLA())) {
        return -1;
    }
    if (!freerdp_settings_set_bool(settings, FreeRDP_TlsSecurity, preferences->securityTLS())) {
        return -1;
    }
    if (!freerdp_settings_set_bool(settings, FreeRDP_RdpSecurity, preferences->securityRDP())) {
        return -1;
    }
    if (!freerdp_settings_set_bool(settings, FreeRDP_ExtSecurity, preferences->securityEXT())) {
        return -1;
    }
    if (!freerdp_settings_set_bool(settings, FreeRDP_ConsoleSession, preferences->consoleMode())) {
        return -1;
    }
    if (preferences->preventSessionLock() && !freerdp_settings_set_uint32(settings, FreeRDP_FakeMouseMotionInterval, 180)) {
        return -1;
    }

    if (!preferences->authPkgList().isEmpty()
        && !freerdp_settings_set_string(settings, FreeRDP_AuthenticationPackageList, preferences->authPkgList().toUtf8().data())) {
        return -1;
    }

    const auto proxyHostAddress = QUrl::fromUserInput(preferences->proxyHost());
    if (preferences->useProxy() && !proxyHostAddress.isEmpty()) {
        int defaultPort = 8080;
        switch (preferences->proxyProtocol()) {
        case RdpHostPreferences::ProxyProtocol::HTTP:
            if (!freerdp_settings_set_uint32(settings, FreeRDP_ProxyType, PROXY_TYPE_HTTP)) {
                return -1;
            }
            break;
        case RdpHostPreferences::ProxyProtocol::SOCKS:
            if (!freerdp_settings_set_uint32(settings, FreeRDP_ProxyType, PROXY_TYPE_SOCKS)) {
                return -1;
            }
            defaultPort = 1080;
            break;
        default:
            if (!freerdp_settings_set_uint32(settings, FreeRDP_ProxyType, PROXY_TYPE_NONE)) {
                return -1;
            }
            break;
        }

        if (!freerdp_settings_set_string(settings, FreeRDP_ProxyHostname, proxyHostAddress.host().toUtf8().data())) {
            return -1;
        }
        if (!freerdp_settings_set_string(settings, FreeRDP_ProxyUsername, preferences->proxyUsername().toUtf8().data())) {
            return -1;
        }
        if (!freerdp_settings_set_string(settings, FreeRDP_ProxyPassword, preferences->proxyPassword().toUtf8().data())) {
            return -1;
        }
        if (!freerdp_settings_set_uint16(settings, FreeRDP_ProxyPort, proxyHostAddress.port(defaultPort))) {
            return -1;
        }
    }

    const auto gatewayServerAddress = QUrl::fromUserInput(preferences->gatewayServer());
    if (preferences->useGateway() && !gatewayServerAddress.isEmpty()) {
        if (!freerdp_settings_set_string(settings, FreeRDP_GatewayHostname, gatewayServerAddress.host().toUtf8().data())) {
            return -1;
        }
        if (!freerdp_settings_set_uint32(settings, FreeRDP_GatewayPort, gatewayServerAddress.port(DefaultGatewayPort))) {
            return -1;
        }
        QString gatewayUser = preferences->gatewayUsername();
        QString gatewayDomain = preferences->gatewayDomain();
        useSignInName(gatewayUser, gatewayDomain, preferences->useDefaultKerberosRealm());
        if (!freerdp_settings_set_string(settings, FreeRDP_GatewayUsername, gatewayUser.toUtf8().data())) {
            return -1;
        }
        if (!freerdp_settings_set_string(settings,
                                         FreeRDP_GatewayPassword,
                                         session->m_ignoreSavedGatewayPassword ? "" : session->m_savedGatewayPassword.toUtf8().data())) {
            return -1;
        }
        if (!freerdp_settings_set_string(settings, FreeRDP_GatewayDomain, gatewayDomain.toUtf8().data())) {
            return -1;
        }
        if (!freerdp_settings_set_bool(settings, FreeRDP_GatewayUseSameCredentials, preferences->gatewayUsername().isEmpty())) {
            return -1;
        }

        switch (preferences->gatewayTransportType()) {
        case RdpHostPreferences::GatewayTransportType::RPC:
            if (!freerdp_settings_set_bool(settings, FreeRDP_GatewayHttpTransport, false)) {
                return -1;
            }
            if (!freerdp_settings_set_bool(settings, FreeRDP_GatewayRpcTransport, true)) {
                return -1;
            }
            break;
        case RdpHostPreferences::GatewayTransportType::HTTP:
            if (!freerdp_settings_set_bool(settings, FreeRDP_GatewayHttpTransport, true)) {
                return -1;
            }
            if (!freerdp_settings_set_bool(settings, FreeRDP_GatewayRpcTransport, false)) {
                return -1;
            }
            break;
        case RdpHostPreferences::GatewayTransportType::Auto:
        default:
            if (!freerdp_settings_set_bool(settings, FreeRDP_GatewayHttpTransport, true)) {
                return -1;
            }
            if (!freerdp_settings_set_bool(settings, FreeRDP_GatewayRpcTransport, true)) {
                return -1;
            }
            break;
        }
        if (!freerdp_settings_set_bool(settings, FreeRDP_GatewayEnabled, true)) {
            return -1;
        }
    }

    // Needed to receive pointer position events.
    // TODO only when "remote cursor" is off.
    freerdp_settings_set_bool(settings, FreeRDP_GrabMouse, true);

    session->m_thread = std::thread(std::bind(&RdpSession::run, session));
    pthread_setname_np(session->m_thread.native_handle(), "rdp_session");

    return 0;
}

int RdpSession::initializeSingleMonitor(rdpSettings *settings, RdpSession *session)
{
    auto preferences = session->m_preferences;
    const qreal outputScale = session->outputScale();

    if (session->m_size.width() < 1 || session->m_size.height() < 1) {
        return -1;
    }

    if (!freerdp_settings_set_uint32(settings, FreeRDP_DesktopWidth, session->m_size.width())) {
        return -1;
    }
    if (!freerdp_settings_set_uint32(settings, FreeRDP_DesktopHeight, session->m_size.height())) {
        return -1;
    }

    UINT32 desktopScaleFactor;
    switch (preferences->desktopScaleFactor()) {
    case RdpHostPreferences::DesktopScaleFactor::Auto: {
        desktopScaleFactor = std::clamp(qRound(outputScale * 100), 100, 500);
    } break;
    case RdpHostPreferences::DesktopScaleFactor::DoNotScale:
        desktopScaleFactor = 100;
        break;
    case RdpHostPreferences::DesktopScaleFactor::Custom:
        desktopScaleFactor = preferences->desktopScaleFactorCustom();
        break;
    }

    UINT32 deviceScaleFactor;
    switch (preferences->deviceScaleFactor()) {
    case RdpHostPreferences::DeviceScaleFactor::Auto:
        /* Pick the nearest valid RDP device scale factor (100/140/180) for the output scale. */
        if (outputScale >= 1.6) {
            deviceScaleFactor = 180;
        } else if (outputScale >= 1.2) {
            deviceScaleFactor = 140;
        } else {
            deviceScaleFactor = 100;
        }
        break;
    case RdpHostPreferences::DeviceScaleFactor::Factor100:
        deviceScaleFactor = 100;
        break;
    case RdpHostPreferences::DeviceScaleFactor::Factor140:
        deviceScaleFactor = 140;
        break;
    case RdpHostPreferences::DeviceScaleFactor::Factor180:
        deviceScaleFactor = 180;
        break;
    }

    UINT32 rdp_orientation;
    if (session->m_size.width() > session->m_size.height()) {
        rdp_orientation = ORIENTATION_LANDSCAPE;
    } else {
        rdp_orientation = ORIENTATION_PORTRAIT;
    }

    std::vector<rdpMonitor> monitors;
    rdpMonitor monitor = {};
    monitor.orig_screen = 0;
    monitor.x = 0;
    monitor.y = 0;
    monitor.width = session->m_size.width();
    monitor.height = session->m_size.height();
    monitor.is_primary = 1;
    monitor.attributes.desktopScaleFactor = desktopScaleFactor;
    monitor.attributes.deviceScaleFactor = deviceScaleFactor;
    monitor.attributes.orientation = rdp_orientation;
    monitor.attributes.physicalWidth = monitor.width;
    monitor.attributes.physicalHeight = monitor.height;
    monitors.emplace_back(monitor);

    qCWarning(KRDC) << "Add single screen size:" << session->m_size << "output scale:" << outputScale << "dpr:" << session->m_view->devicePixelRatio()
                    << "phy:" << monitor.attributes.physicalWidth << "x" << monitor.attributes.physicalHeight
                    << "desktopScale:" << monitor.attributes.desktopScaleFactor << "deviceScale" << monitor.attributes.deviceScaleFactor;

    // Also set the scale factors as standalone settings so that rdpdisp and
    // other FreeRDP subsystems that read FreeRDP_DesktopScaleFactor /
    // FreeRDP_DeviceScaleFactor directly (e.g. dynamic resize via DISP channel)
    // pick up the correct values.
    if (!freerdp_settings_set_uint32(settings, FreeRDP_DesktopScaleFactor, desktopScaleFactor)) {
        return -1;
    }
    if (!freerdp_settings_set_uint32(settings, FreeRDP_DeviceScaleFactor, deviceScaleFactor)) {
        return -1;
    }

    if (!freerdp_settings_set_monitor_def_array_sorted(settings, monitors.data(), monitors.size())) {
        return -1;
    }

    // Allocate MonitorIds
    if (!freerdp_settings_set_pointer_len(settings, FreeRDP_MonitorIds, nullptr, monitors.size())) {
        return -1;
    }
    for (auto monitor : monitors) {
        if (!freerdp_settings_set_pointer_array(settings, FreeRDP_MonitorIds, monitor.orig_screen, &monitor.orig_screen)) {
            return -1;
        }
    }
    if (!freerdp_settings_set_uint32(settings, FreeRDP_NumMonitorIds, monitors.size())) {
        return -1;
    }
    if (!freerdp_settings_set_uint32(settings, FreeRDP_MonitorCount, monitors.size())) {
        return -1;
    }

    if (preferences->resolution() == RdpHostPreferences::Resolution::MatchWindow) {
        if (!freerdp_settings_set_bool(settings, FreeRDP_SupportDisplayControl, true)) {
            return -1;
        }
        if (!freerdp_settings_set_bool(settings, FreeRDP_DynamicResolutionUpdate, true)) {
            return -1;
        }
    }

    return 0;
}

int RdpSession::initializeMultiMonitor(rdpSettings *settings, RdpSession *session)
{
    auto preferences = session->m_preferences;

    if (session->m_size.width() < 1 || session->m_size.height() < 1) {
        return -1;
    }

    if (!freerdp_settings_set_bool(settings, FreeRDP_UseMultimon, TRUE)) {
        return -1;
    }

    const auto screens = QGuiApplication::screens();
    if (screens.isEmpty()) {
        return -1;
    }
    const auto screenLayout = rdpScreenLayout(screens, session->m_outputScaleFactors);
    if (screenLayout.empty()) {
        return -1;
    }

    // Allocate monitors definitions
    std::vector<rdpMonitor> monitors;
    for (const auto &localScreen : screenLayout) {
        rdpMonitor monitor = {};
        QScreen *screen = localScreen.screen;
        const QRect rect = localScreen.rdpRect;

        UINT32 desktopScaleFactor;
        switch (preferences->desktopScaleFactor()) {
        case RdpHostPreferences::DesktopScaleFactor::Auto:
            /* windows uses 96 dpi as 'default' and the scale factors are in percent. */
            desktopScaleFactor = std::clamp(qRound(localScreen.scale * 100), 100, 500);
            break;
        case RdpHostPreferences::DesktopScaleFactor::DoNotScale:
            desktopScaleFactor = 100;
            break;
        case RdpHostPreferences::DesktopScaleFactor::Custom:
            desktopScaleFactor = preferences->desktopScaleFactorCustom();
            break;
        }

        UINT32 deviceScaleFactor;
        switch (preferences->deviceScaleFactor()) {
        case RdpHostPreferences::DeviceScaleFactor::Auto:
            /* Pick the nearest valid RDP device scale factor (100/140/180) for the output scale. */
            if (localScreen.scale >= 1.6) {
                deviceScaleFactor = 180;
            } else if (localScreen.scale >= 1.2) {
                deviceScaleFactor = 140;
            } else {
                deviceScaleFactor = 100;
            }
            break;
        case RdpHostPreferences::DeviceScaleFactor::Factor100:
            deviceScaleFactor = 100;
            break;
        case RdpHostPreferences::DeviceScaleFactor::Factor140:
            deviceScaleFactor = 140;
            break;
        case RdpHostPreferences::DeviceScaleFactor::Factor180:
            deviceScaleFactor = 180;
            break;
        }

        UINT32 rdp_orientation;
        switch (screen->orientation()) {
        case Qt::PortraitOrientation:
            rdp_orientation = ORIENTATION_PORTRAIT;
            break;
        case Qt::InvertedPortraitOrientation:
            rdp_orientation = ORIENTATION_PORTRAIT_FLIPPED;
            break;
        case Qt::InvertedLandscapeOrientation:
            rdp_orientation = ORIENTATION_LANDSCAPE_FLIPPED;
            break;
        case Qt::LandscapeOrientation:
        default:
            rdp_orientation = ORIENTATION_LANDSCAPE;
            break;
        }

        monitor.orig_screen = localScreen.id;
        monitor.x = rect.x();
        monitor.y = rect.y();
        monitor.width = rect.width();
        monitor.height = rect.height();
        monitor.is_primary = (screen == QGuiApplication::primaryScreen());
        monitor.attributes.desktopScaleFactor = desktopScaleFactor;
        monitor.attributes.deviceScaleFactor = deviceScaleFactor;
        monitor.attributes.orientation = rdp_orientation;
        monitor.attributes.physicalWidth = static_cast<UINT32>(screen->physicalSize().width());
        monitor.attributes.physicalHeight = static_cast<UINT32>(screen->physicalSize().height());
        monitors.emplace_back(monitor);

        qCWarning(KRDC) << "Add screen:" << localScreen.id << "/" << screenLayout.size() << "primary:" << monitor.is_primary
                        << "logical geom:" << localScreen.logicalRect << "rdp geom:" << rect << "output scale:" << localScreen.scale
                        << "dpr:" << screen->devicePixelRatio() << "phy:" << monitor.attributes.physicalWidth << "x" << monitor.attributes.physicalHeight
                        << "scale:" << monitor.attributes.desktopScaleFactor << "deviceScale" << monitor.attributes.deviceScaleFactor;
    }

    // Set the primary monitor's scale factors as standalone settings so that
    // rdpdisp and other FreeRDP subsystems that read FreeRDP_DesktopScaleFactor /
    // FreeRDP_DeviceScaleFactor directly (e.g. dynamic resize via DISP channel)
    // pick up the correct values.
    for (const auto &m : monitors) {
        if (m.is_primary) {
            if (!freerdp_settings_set_uint32(settings, FreeRDP_DesktopScaleFactor, m.attributes.desktopScaleFactor)) {
                return -1;
            }
            if (!freerdp_settings_set_uint32(settings, FreeRDP_DeviceScaleFactor, m.attributes.deviceScaleFactor)) {
                return -1;
            }
            break;
        }
    }

    if (!freerdp_settings_set_monitor_def_array_sorted(settings, monitors.data(), monitors.size())) {
        return -1;
    }

    // FreeRDP moves the primary monitor to (0, 0). Build the framebuffer
    // geometry from the translated definitions rather than from Qt's local
    // desktop coordinates.
    QRect framebufferGeometry;
    for (size_t index = 0; index < monitors.size(); ++index) {
        const auto *monitor = static_cast<const rdpMonitor *>(freerdp_settings_get_pointer_array(settings, FreeRDP_MonitorDefArray, index));
        if (!monitor) {
            return -1;
        }
        framebufferGeometry = framebufferGeometry.united(QRect{monitor->x, monitor->y, monitor->width, monitor->height});
    }

    if (!freerdp_settings_set_uint32(settings, FreeRDP_DesktopWidth, framebufferGeometry.width())) {
        return -1;
    }
    if (!freerdp_settings_set_uint32(settings, FreeRDP_DesktopHeight, framebufferGeometry.height())) {
        return -1;
    }

    // GDI exposes the framebuffer with its origin at the top-left. Keep
    // normalized rectangles for painting and pointer input.
    for (size_t index = 0; index < monitors.size(); ++index) {
        const auto *monitor = static_cast<const rdpMonitor *>(freerdp_settings_get_pointer_array(settings, FreeRDP_MonitorDefArray, index));
        if (!monitor) {
            return -1;
        }
        RdpSession::MonitorGeometry geometry;
        geometry.id = static_cast<int>(monitor->orig_screen);
        geometry.virtualRect = QRect{monitor->x - framebufferGeometry.x(), monitor->y - framebufferGeometry.y(), monitor->width, monitor->height};
        geometry.primary = monitor->is_primary != 0;
        session->m_monitors.push_back(geometry);
    }

    // Allocate MonitorIds
    if (!freerdp_settings_set_pointer_len(settings, FreeRDP_MonitorIds, nullptr, monitors.size())) {
        return -1;
    }
    for (auto monitor : monitors) {
        if (!freerdp_settings_set_pointer_array(settings, FreeRDP_MonitorIds, monitor.orig_screen, &monitor.orig_screen)) {
            return -1;
        }
    }
    if (!freerdp_settings_set_uint32(settings, FreeRDP_NumMonitorIds, monitors.size())) {
        return -1;
    }
    if (!freerdp_settings_set_uint32(settings, FreeRDP_MonitorCount, monitors.size())) {
        return -1;
    }

    return 0;
}

int RdpSession::clientContextStop(rdpContext *context)
{
    auto kcontext = reinterpret_cast<RdpContext *>(context);
    WINPR_ASSERT(kcontext);

    /* We do not want to use freerdp_abort_connect_context here.
     * It would change the exit code and we do not want that. */
    HANDLE event = freerdp_abort_event(context);
    if (!SetEvent(event))
        return -1;

    WINPR_ASSERT(kcontext->session);
    if (kcontext->session->m_thread.joinable()) {
        kcontext->session->m_thread.join();
    }

    return 0;
}

RDP_CLIENT_ENTRY_POINTS RdpSession::RdpClientEntry()
{
    RDP_CLIENT_ENTRY_POINTS entry = {};

    entry.Version = RDP_CLIENT_INTERFACE_VERSION;
    entry.Size = sizeof(RDP_CLIENT_ENTRY_POINTS_V1);
    entry.GlobalInit = clientGlobalInit;
    entry.GlobalUninit = clientGlobalUninit;
    entry.ContextSize = sizeof(RdpContext);
    entry.ClientNew = clientContextNew;
    entry.ClientFree = clientContextFree;
    entry.ClientStart = clientContextStart;
    entry.ClientStop = clientContextStop;

    return entry;
}

BOOL RdpSession::endPaint(rdpContext *context)
{
    WINPR_ASSERT(context);
    auto session = reinterpret_cast<RdpContext *>(context)->session;
    WINPR_ASSERT(session);

    auto gdi = context->gdi;
    if (!gdi || !gdi->primary || !gdi->primary->hdc || !gdi->primary->hdc->hwnd || !gdi->primary->hdc->hwnd->invalid) {
        return false;
    }

    auto hwnd = gdi->primary->hdc->hwnd;
    if (hwnd->invalid->null) {
        return true;
    }

    const INT32 ninvalid = hwnd->ninvalid;
    const GDI_RGN *cinvalid = hwnd->cinvalid;
    if (ninvalid < 1) {
        return true;
    }

    for (INT32 x = 0; x < ninvalid; x++) {
        auto &rgn = cinvalid[x];
        auto rect = QRect{rgn.x, rgn.y, rgn.w, rgn.h};
        Q_EMIT session->rectangleUpdated(rect, session->m_size);
    }

    hwnd->invalid->null = TRUE;
    hwnd->ninvalid = 0;
    return true;
}

BOOL RdpSession::resizeDisplay(rdpContext *context)
{
    WINPR_ASSERT(context);
    auto session = reinterpret_cast<RdpContext *>(context)->session;
    WINPR_ASSERT(session);

    auto gdi = context->gdi;
    WINPR_ASSERT(gdi);

    auto settings = context->settings;
    WINPR_ASSERT(settings);

    auto &buffer = session->m_videoBuffer;
    buffer =
        QImage(freerdp_settings_get_uint32(settings, FreeRDP_DesktopWidth), freerdp_settings_get_uint32(settings, FreeRDP_DesktopHeight), QImage::Format_RGB32);

    if (!gdi_resize_ex(gdi, buffer.width(), buffer.height(), buffer.bytesPerLine(), PIXEL_FORMAT_BGRX32, buffer.bits(), nullptr)) {
        qCWarning(KRDC) << "Failed resizing GDI subsystem";
        return false;
    }

    session->m_size = buffer.size();
    Q_EMIT session->sizeChanged();

    return true;
}

BOOL RdpSession::playSound(rdpContext *context, const PLAY_SOUND_UPDATE *play_sound)
{
    Q_UNUSED(context);
    Q_UNUSED(play_sound);
    QApplication::beep();
    return true;
}

void RdpSession::channelInitialized(void *context, const ChannelInitializedEventArgs *e)
{
#ifdef HAVE_RDPDR_HOTPLUG
    // The drive redirection channel is initialized before it checks for drives.
    if (strcmp(e->name, RDPDR_SVC_CHANNEL_NAME) == 0) {
        auto krdp = reinterpret_cast<RdpContext *>(context);
        WINPR_ASSERT(krdp);

        auto session = krdp->session;
        WINPR_ASSERT(session);

        if (session->m_removableDrives) {
            auto rdpdr = reinterpret_cast<RdpdrClientContext *>(e->pInterface);
            WINPR_ASSERT(rdpdr);
            session->m_removableDrives->attach(rdpdr);
        }
    }
#else
    Q_UNUSED(context)
    Q_UNUSED(e)
#endif
}

void RdpSession::channelConnected(void *context, const ChannelConnectedEventArgs *e)
{
    if (strcmp(e->name, CLIPRDR_SVC_CHANNEL_NAME) == 0) {
        CliprdrClientContext *cliprdr = (CliprdrClientContext *)e->pInterface;

        auto krdp = reinterpret_cast<RdpContext *>(context);
        WINPR_ASSERT(krdp);

        auto session = krdp->session;
        WINPR_ASSERT(session);

        session->initializeClipboard(krdp, cliprdr);
    } else if (strcmp(e->name, DISP_DVC_CHANNEL_NAME) == 0) {
        auto krdp = reinterpret_cast<RdpContext *>(context);
        WINPR_ASSERT(krdp);

        auto session = krdp->session;
        WINPR_ASSERT(session);

        auto disp = reinterpret_cast<DispClientContext *>(e->pInterface);
        WINPR_ASSERT(disp);

        session->initializeDisplay(krdp, disp);
    } else {
        freerdp_client_OnChannelConnectedEventHandler(context, e);
    }
}

void RdpSession::channelDisconnected(void *context, const ChannelDisconnectedEventArgs *e)
{
    if (strcmp(e->name, CLIPRDR_SVC_CHANNEL_NAME) == 0) {
        auto session = reinterpret_cast<RdpContext *>(context)->session;
        WINPR_ASSERT(session);

        session->destroyClipboard();
    } else if (strcmp(e->name, DISP_DVC_CHANNEL_NAME) == 0) {
        auto session = reinterpret_cast<RdpContext *>(context)->session;
        WINPR_ASSERT(session);

        auto disp = reinterpret_cast<DispClientContext *>(e->pInterface);
        WINPR_ASSERT(disp);
        Q_UNUSED(disp);
        session->destroyDisplay();
    } else {
        freerdp_client_OnChannelDisconnectedEventHandler(context, e);
    }
}

QString Certificate::toString() const
{
    return i18nc("@label", "Host: %1:%2\nCommon Name: %3\nSubject: %4\nIssuer: %5\nFingerprint: %6\n", host, port, commonName, subject, issuer, fingerprint);
}

RdpSession::RdpSession(RdpView *view)
    : QObject(nullptr)
    , m_view(view)
    , m_firstPasswordTry(true)
{
    auto entry = RdpClientEntry();
    m_context.rdp = freerdp_client_context_new(&entry);
    m_context.krdp->session = this;
}

RdpSession::~RdpSession()
{
    stop();
    freerdp_client_context_free(m_context.rdp);
}

RdpSession::State RdpSession::state() const
{
    return m_state;
}

QString RdpSession::host() const
{
    return m_host;
}

void RdpSession::setHost(const QString &newHost)
{
    m_host = newHost;
}

QString RdpSession::user() const
{
    return m_user;
}

void RdpSession::setUser(const QString &newUser)
{
    m_user = newUser;
}

QString RdpSession::domain() const
{
    return m_domain;
}

void RdpSession::setDomain(const QString &newDomain)
{
    m_domain = newDomain;
}

QString RdpSession::password() const
{
    return m_password;
}

void RdpSession::setPassword(const QString &newPassword)
{
    m_password = newPassword;
}

int RdpSession::port() const
{
    return m_port;
}

void RdpSession::setPort(int port)
{
    m_port = port;
}

void RdpSession::provideLogin(const Login &login)
{
    std::scoped_lock lock(m_promptMutex);
    m_loginAnswer = login;
    m_promptCondition.notify_all();
}

void RdpSession::provideCertificateResult(CertificateResult result)
{
    std::scoped_lock lock(m_promptMutex);
    m_certificateAnswer = result;
    m_promptCondition.notify_all();
}

void RdpSession::cancelPrompt()
{
    std::scoped_lock lock(m_promptMutex);
    m_stopping = true;
    m_promptCondition.notify_all();
}

template<typename Answer>
std::optional<Answer> RdpSession::waitForAnswer(std::optional<Answer> &answer)
{
    std::unique_lock lock(m_promptMutex);
    m_promptCondition.wait(lock, [this, &answer] {
        return m_stopping || answer;
    });
    if (m_stopping) {
        return std::nullopt;
    }
    return std::exchange(answer, std::nullopt);
}

DWORD RdpSession::waitForCertificateResult()
{
    switch (waitForAnswer(m_certificateAnswer).value_or(CertificateResult::DoNotAccept)) {
    case CertificateResult::DoNotAccept:
        return 0;
    case CertificateResult::AcceptTemporarily:
        return 2;
    case CertificateResult::AcceptPermanently:
        return 1;
    }

    return 0;
}

void RdpSession::setHostPreferences(RdpHostPreferences *preferences)
{
    m_preferences = preferences;
}

QSize RdpSession::size() const
{
    return m_size;
}

void RdpSession::setSize(QSize size)
{
    m_size = size;
}

qreal RdpSession::outputScale() const
{
    QScreen *screen = m_view->screen();
    if (!screen) {
        return m_view->devicePixelRatio();
    }
    return m_outputScaleFactors.value(screen->name(), screen->devicePixelRatio());
}

bool RdpSession::start()
{
    // KScreen communicates with the compositor through D-Bus and must be
    // queried from Qt's GUI thread, before FreeRDP starts its worker thread.
    m_outputScaleFactors = outputScaleFactors();
    m_errorEmitted = false;
    m_useDefaultKerberosRealm = m_preferences->useDefaultKerberosRealm();

    const qreal scale = outputScale();
    switch (m_preferences->resolution()) {
    case RdpHostPreferences::Resolution::MatchScreen: {
        if (QScreen *screen = m_view->screen()) {
            const QSize logicalSize = screen->geometry().size();
            m_size = QSize{qRound(logicalSize.width() * scale), qRound(logicalSize.height() * scale)};
        }
        break;
    }
    case RdpHostPreferences::Resolution::MatchWindow:
    case RdpHostPreferences::Resolution::FixedWindow: {
        if (QWidget *parent = m_view->parentWidget()) {
            const QSize logicalSize = parent->size();
            m_size = QSize{qRound(logicalSize.width() * scale), qRound(logicalSize.height() * scale)};
        }
        break;
    }
    default:
        break;
    }

    if (freerdp_client_start(m_context.rdp) == CHANNEL_RC_OK) {
        return true;
    }

    qWarning(KRDC) << "freerdp_client_start() failed";
    return false;
}

void RdpSession::stop()
{
    cancelPrompt();
    freerdp_client_stop(m_context.rdp);
}

void RdpSession::stopInBackground(std::shared_ptr<RdpSession> session)
{
    session->disconnect();
    SetEvent(freerdp_abort_event(session->m_context.rdp));
    session->cancelPrompt();
    QThreadPool::globalInstance()->start([session = std::move(session)]() {
        session->stop();
    });
}

const QImage *RdpSession::videoBuffer() const
{
    return &m_videoBuffer;
}

bool RdpSession::sendUnicodeCharacter(char32_t character)
{
    rdpSettings *settings = m_context.rdp->settings;
    if (!freerdp_settings_get_bool(settings, FreeRDP_UnicodeInput)) {
        return false;
    }

    if (m_needKeyStateSync) {
        m_needKeyStateSync = false;
        syncKeyState();
    }

    auto input = m_context.rdp->input;
    const QString units = QString::fromUcs4(&character, 1);
    for (const QChar unit : units) {
        if (!freerdp_input_send_unicode_keyboard_event(input, 0, unit.unicode())
            || !freerdp_input_send_unicode_keyboard_event(input, KBD_FLAGS_RELEASE, unit.unicode())) {
            return false;
        }
    }
    return true;
}

bool RdpSession::sendEvent(QEvent *event, QWidget *source)
{
    return sendEvent(event, source, QRect{0, 0, m_size.width(), m_size.height()});
}

bool RdpSession::sendEvent(QEvent *event, QWidget *source, const QRect &remoteRect)
{
    auto input = m_context.rdp->input;

    switch (event->type()) {
    case QEvent::KeyPress:
    case QEvent::KeyRelease: {
        if (m_needKeyStateSync) {
            m_needKeyStateSync = false;
            syncKeyState();
        }
        auto keyEvent = static_cast<QKeyEvent *>(event);
        auto keyboardType = freerdp_settings_get_uint32(m_context.rdp->settings, FreeRDP_KeyboardType);
        const DWORD vc = GetVirtualKeyCodeFromKeycode(keyEvent->nativeScanCode(), WINPR_KEYCODE_TYPE_XKB);
        const DWORD code = GetVirtualScanCodeFromVirtualKeyCode(vc, keyboardType);
        freerdp_input_send_keyboard_event_ex(input, keyEvent->type() == QEvent::KeyPress, keyEvent->isAutoRepeat(), code);
        return true;
    }
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::MouseButtonDblClick:
    case QEvent::MouseMove: {
        auto mouseEvent = static_cast<QMouseEvent *>(event);
        // The remote pixel under the pointer; the epsilon stops exact pixel positions rounding down.
        const auto position = mouseEvent->position();
        const qreal x = remoteRect.x() + std::floor(position.x() * remoteRect.width() / source->width() + 1e-6);
        const qreal y = remoteRect.y() + std::floor(position.y() * remoteRect.height() / source->height() + 1e-6);

        bool extendedEvent = false;
        UINT16 flags = 0;

        switch (mouseEvent->button()) {
        case Qt::LeftButton:
            flags |= PTR_FLAGS_BUTTON1;
            break;
        case Qt::RightButton:
            flags |= PTR_FLAGS_BUTTON2;
            break;
        case Qt::MiddleButton:
            flags |= PTR_FLAGS_BUTTON3;
            break;
        case Qt::BackButton:
            flags |= PTR_XFLAGS_BUTTON1;
            extendedEvent = true;
            break;
        case Qt::ForwardButton:
            flags |= PTR_XFLAGS_BUTTON2;
            extendedEvent = true;
            break;
        default:
            break;
        }

        if (mouseEvent->type() == QEvent::MouseButtonPress || mouseEvent->type() == QEvent::MouseButtonDblClick) {
            if (extendedEvent) {
                flags |= PTR_XFLAGS_DOWN;
            } else {
                flags |= PTR_FLAGS_DOWN;
            }
        } else if (mouseEvent->type() == QEvent::MouseMove) {
            flags |= PTR_FLAGS_MOVE;
        }

        if (extendedEvent) {
            freerdp_input_send_extended_mouse_event(input, flags, uint16_t(x), uint16_t(y));
        } else {
            freerdp_input_send_mouse_event(input, flags, uint16_t(x), uint16_t(y));
        }

        return true;
    }
    case QEvent::Wheel: {
        auto wheelEvent = static_cast<QWheelEvent *>(event);
        auto delta = wheelEvent->angleDelta();

        uint16_t flags = 0;
        uint16_t value = 0;
        if (delta.y() != 0) {
            value = std::clamp(std::abs(delta.y()), 0, 0xFF);
            flags |= PTR_FLAGS_WHEEL;
            if (wheelEvent->angleDelta().y() < 0) {
                flags |= PTR_FLAGS_WHEEL_NEGATIVE;
                flags = (flags & 0xFF00) | (0x100 - value);
            } else {
                flags |= value;
            }
        } else if (delta.x() != 0) {
            value = std::clamp(std::abs(delta.x()), 0, 0xFF);
            flags |= PTR_FLAGS_HWHEEL;
            if (wheelEvent->angleDelta().x() < 0) {
                flags |= PTR_FLAGS_WHEEL_NEGATIVE;
                flags = (flags & 0xFF00) | (0x100 - value);
            } else {
                flags |= value;
            }
        } else {
            break;
        }

        // The remote pixel under the pointer; the epsilon stops exact pixel positions rounding down.
        const auto position = wheelEvent->position();
        const qreal x = remoteRect.x() + std::floor(position.x() * remoteRect.width() / source->width() + 1e-6);
        const qreal y = remoteRect.y() + std::floor(position.y() * remoteRect.height() / source->height() + 1e-6);

        freerdp_input_send_mouse_event(input, flags, uint16_t(x), uint16_t(y));
        return true;
    }
    default:
        break;
    }

    return QObject::event(event);
}

bool RdpSession::syncKeyState()
{
    auto input = m_context.rdp->input;
    if (!input) {
        return false;
    }

    UINT16 flags = 0;

    if (m_view->isCapsLockEnabled())
        flags |= KBD_SYNC_CAPS_LOCK;
    if (m_view->isNumLockEnabled())
        flags |= KBD_SYNC_NUM_LOCK;
    if (m_view->isScrollLockEnabled())
        flags |= KBD_SYNC_SCROLL_LOCK;

    qCDebug(KRDC) << "Sync key state: " << flags;
    return freerdp_input_send_synchronize_event(input, flags);
}

void RdpSession::setState(RdpSession::State newState)
{
    if (newState == m_state) {
        return;
    }

    m_state = newState;
    Q_EMIT stateChanged();
}

bool RdpSession::onAuthenticateGateway(char **username, char **password, char **domain)
{
    Q_EMIT onGatewayAuthRequested(QString::fromUtf8(*username), QString::fromUtf8(*domain));

    const auto login = waitForAnswer(m_loginAnswer);
    if (!login) {
        return false;
    }

    free(*username);
    *username = _strdup(login->user.toUtf8().data());
    free(*domain);
    *domain = _strdup(login->domain.toUtf8().data());
    free(*password);
    *password = _strdup(login->password.toUtf8().data());

    return true;
}

bool RdpSession::onAuthenticate(char **username, char **password, char **domain)
{
    Q_UNUSED(domain);

    if (m_firstPasswordTry && m_user.size()) {
        free(*username);
        *username = _strdup(m_user.toUtf8().data());

        free(*domain);
        *domain = nullptr;
        if (m_domain.size()) {
            *domain = _strdup(m_domain.toUtf8().data());
        }

        free(*password);
        *password = nullptr;
        if (m_password.size()) {
            *password = _strdup(m_password.toUtf8().data());
            m_firstPasswordTry = false;
            return true;
        }
    }

    Q_EMIT onAuthRequested();

    const auto login = waitForAnswer(m_loginAnswer);
    if (!login) {
        return false;
    }
    m_user = login->user;
    m_domain = login->domain;
    m_password = login->password;

    free(*username);
    *username = _strdup(m_user.toUtf8().data());
    free(*domain);
    *domain = _strdup(m_domain.toUtf8().data());
    free(*password);
    *password = _strdup(m_password.toUtf8().data());

    return true;
}

void RdpSession::run()
{
    auto instance = m_context.rdp->instance;

    if (!freerdp_connect(instance)) {
        qWarning(KRDC) << "Unable to connect";
        emitErrorMessage();
        return;
    }

    auto timer = CreateWaitableTimerA(nullptr, FALSE, "rdp-session-timer");
    if (!timer) {
        return;
    }

    LARGE_INTEGER due;
    due.QuadPart = 0;
    if (!SetWaitableTimer(timer, &due, 1, nullptr, nullptr, false)) {
        CloseHandle(timer);
        return;
    }

    setState(State::Running);

    HANDLE handles[MAXIMUM_WAIT_OBJECTS] = {};
    while (!freerdp_shall_disconnect_context(m_context.rdp)) {
        // Run retries here so they finish before FreeRDP can close the channel,
        // including during redirection in freerdp_check_event_handles().
        if (m_clipboard) {
            m_clipboard->retryFormatDataRequest();
        }

        handles[0] = timer;
        auto count = freerdp_get_event_handles(m_context.rdp, &handles[1], ARRAYSIZE(handles) - 1);

        auto status = WaitForMultipleObjects(count, handles, FALSE, INFINITE);
        if (status == WAIT_FAILED) {
            emitErrorMessage();
            break;
        }

        if (freerdp_check_event_handles(m_context.rdp) != TRUE) {
            emitErrorMessage();
            break;
        }
    }

    freerdp_disconnect(instance);
    CloseHandle(timer);
}

void RdpSession::emitErrorMessage()
{
    const unsigned int error = freerdp_get_last_error(m_context.rdp);

    // Called from run() and again from postDisconnect(); report the first real error only.
    if (error == FREERDP_ERROR_SUCCESS || error == FREERDP_ERROR_CONNECT_CANCELLED || m_errorEmitted) {
        return;
    }
    m_errorEmitted = true;

    auto name = freerdp_get_last_error_name(error);
    auto description = freerdp_get_last_error_string(error);
    qCDebug(KRDC) << name << description;

    Q_EMIT errorMessage(error);
}

void RdpSession::initializeClipboard(RdpContext *krdp, CliprdrClientContext *cliprdr)
{
    if (!krdp || !cliprdr) {
        return;
    }
    std::lock_guard lock(m_clipboardMutex);
    m_clipboard = std::make_unique<RdpClipboard>(krdp, cliprdr);
}

void RdpSession::destroyClipboard()
{
    std::lock_guard lock(m_clipboardMutex);
    if (m_clipboard) {
        m_clipboard.reset(nullptr);
    }
}

bool RdpSession::sendClipboard(const QMimeData *data)
{
    std::lock_guard lock(m_clipboardMutex);
    if (!m_clipboard) {
        return false;
    }

    return m_clipboard->sendClipboard(data);
}

void RdpSession::initializeDisplay(RdpContext *krdp, DispClientContext *disp)
{
    if (!krdp || !disp) {
        return;
    }
    std::lock_guard lock(m_displayMutex);
    m_display = std::make_unique<RdpDisplay>(krdp, disp, m_requestedDisplaySize);
}

void RdpSession::destroyDisplay()
{
    std::lock_guard lock(m_displayMutex);
    if (m_display) {
        m_display.reset(nullptr);
    }
}

void RdpSession::remoteClipboardChanged(QMimeData *data)
{
    // Called on a FreeRDP thread, where the view may be deleted at any time.
    QMetaObject::invokeMethod(
        this,
        [this, owned = std::unique_ptr<QMimeData>(data)]() mutable {
            if (m_view) {
                m_view->remoteClipboardChanged(owned.release());
            }
        },
        Qt::QueuedConnection);
}

bool RdpSession::sendResizeEvent(const QSize newSize)
{
    // The display-control resize path currently describes a single monitor.
    // Sending it for a fixed-size or multi-monitor session replaces the
    // negotiated monitor layout with NumMonitors=1. Dynamic resize is only
    // enabled and meaningful for MatchWindow sessions.
    if (!newSize.isValid() || !m_preferences || m_preferences->resolution() != RdpHostPreferences::Resolution::MatchWindow) {
        return false;
    }

    std::lock_guard lock(m_displayMutex);
    m_requestedDisplaySize = newSize;
    if (!m_display) {
        return false;
    }

    return m_display->sendResizeEvent(newSize);
}

void RdpSession::setRemoteCursor(const QCursor &cursor)
{
    Q_EMIT cursorChanged(cursor);
}

void RdpSession::setRemoteCursorPosition(QPoint position)
{
    Q_EMIT cursorPositionChanged(position);
}
