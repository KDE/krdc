/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "fakerdpserver.h"

#include <QFile>
#include <QSocketNotifier>

#include <freerdp/crypto/certificate.h>
#include <freerdp/crypto/privatekey.h>
#include <freerdp/freerdp.h>
#include <freerdp/input.h>

#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

#include <sys/socket.h>
#include <unistd.h>

#include <cstdio>
#include <utility>

#ifdef HAVE_FREERDP_SERVER
#include <QMetaObject>
#include <freerdp/channels/channels.h>
#include <freerdp/channels/wtsvc.h>
#include <mutex>
#include <vector>
#include <winpr/synch.h>
#include <winpr/wtsapi.h>
#endif

struct PeerContext {
    rdpContext context;
    FakeRdpServer *server;
};

static void record(rdpInput *input, const QString &event, UINT16 flags)
{
    reinterpret_cast<PeerContext *>(input->context)->server->keyboardEvents << event + QLatin1String(flags & KBD_FLAGS_RELEASE ? " up" : " down");
}

static BOOL recordKey(rdpInput *input, UINT16 flags, UINT8 code)
{
    record(input, QString::asprintf("key %s%02x", flags & KBD_FLAGS_EXTENDED ? "e0 " : "", code), flags);
    return TRUE;
}

static BOOL recordText(rdpInput *input, UINT16 flags, UINT16 code)
{
    record(input, QString::asprintf("text U+%04X", code), flags);
    return TRUE;
}

static BOOL recordMouse(rdpInput *input, UINT16 flags, UINT16 x, UINT16 y)
{
    reinterpret_cast<PeerContext *>(input->context)->server->mouseEvents << QString::asprintf("ptr %04x %u,%u", flags, x, y);
    return TRUE;
}

static BOOL recordExtendedMouse(rdpInput *input, UINT16 flags, UINT16 x, UINT16 y)
{
    reinterpret_cast<PeerContext *>(input->context)->server->mouseEvents << QString::asprintf("ext %04x %u,%u", flags, x, y);
    return TRUE;
}

static BOOL activate(freerdp_peer *peer)
{
    reinterpret_cast<PeerContext *>(peer->context)->server->keyboardLayout = freerdp_settings_get_uint32(peer->context->settings, FreeRDP_KeyboardLayout);
    return TRUE;
}

#ifdef HAVE_FREERDP_SERVER
static UINT onClientCapabilities(CliprdrServerContext *context, const CLIPRDR_CAPABILITIES *)
{
    reinterpret_cast<FakeRdpServer *>(context->custom)->clipboardReady = true;
    return CHANNEL_RC_OK;
}

static UINT onClientFormatList(CliprdrServerContext *context, const CLIPRDR_FORMAT_LIST *formatList)
{
    auto *server = reinterpret_cast<FakeRdpServer *>(context->custom);
    QList<FakeRdpServer::ClipboardFormat> formats;
    formats.reserve(qsizetype(formatList->numFormats));
    for (UINT32 i = 0; i < formatList->numFormats; ++i) {
        const CLIPRDR_FORMAT &format = formatList->formats[i];
        formats.append({format.formatId, format.formatName ? QString::fromUtf8(format.formatName) : QString()});
    }
    server->clientFormatLists.append(std::move(formats));

    CLIPRDR_FORMAT_LIST_RESPONSE response = {};
    response.common.msgType = CB_FORMAT_LIST_RESPONSE;
    response.common.msgFlags = CB_RESPONSE_OK;
    return context->ServerFormatListResponse(context, &response);
}

static UINT onClientFormatDataRequest(CliprdrServerContext *context, const CLIPRDR_FORMAT_DATA_REQUEST *request)
{
    auto *server = reinterpret_cast<FakeRdpServer *>(context->custom);
    server->clientDataRequests.append(request->requestedFormatId);

    std::optional<QByteArray> payload;
    if (server->onClientFormatDataRequest) {
        payload = server->onClientFormatDataRequest(request->requestedFormatId);
    }

    CLIPRDR_FORMAT_DATA_RESPONSE response = {};
    response.common.msgType = CB_FORMAT_DATA_RESPONSE;
    if (payload) {
        response.common.msgFlags = CB_RESPONSE_OK;
        response.common.dataLen = UINT32(payload->size());
        response.requestedFormatData = reinterpret_cast<const BYTE *>(payload->constData());
    } else {
        response.common.msgFlags = CB_RESPONSE_FAIL;
    }
    return context->ServerFormatDataResponse(context, &response);
}

static UINT onClientFormatDataResponse(CliprdrServerContext *context, const CLIPRDR_FORMAT_DATA_RESPONSE *response)
{
    auto *server = reinterpret_cast<FakeRdpServer *>(context->custom);
    const bool ok = (response->common.msgFlags & CB_RESPONSE_OK) != 0;
    QByteArray data;
    if (ok && response->requestedFormatData && response->common.dataLen > 0) {
        data = QByteArray(reinterpret_cast<const char *>(response->requestedFormatData), qsizetype(response->common.dataLen));
    }
    server->clientDataResponses.append({ok, std::move(data)});
    return CHANNEL_RC_OK;
}

BOOL FakeRdpServer::onActivate(freerdp_peer *peer)
{
    if (!activate(peer)) {
        return FALSE;
    }
    reinterpret_cast<PeerContext *>(peer->context)->server->activateChannels();
    return TRUE;
}

BOOL FakeRdpServer::onDvcCreation(void *userdata, UINT32 channelId, INT32 creationStatus)
{
    auto *server = reinterpret_cast<FakeRdpServer *>(userdata);
    if (server->m_dispChannelId && *server->m_dispChannelId == channelId) {
        server->dispCreationStatus = creationStatus;
    }
    return TRUE;
}

BOOL FakeRdpServer::onDispChannelIdAssigned(DispServerContext *context, UINT32 channelId)
{
    reinterpret_cast<FakeRdpServer *>(context->custom)->m_dispChannelId = channelId;
    return TRUE;
}

UINT FakeRdpServer::onDispMonitorLayout(DispServerContext *context, const DISPLAY_CONTROL_MONITOR_LAYOUT_PDU *pdu)
{
    auto *server = reinterpret_cast<FakeRdpServer *>(context->custom);
    const quint64 connectionId = server->m_connectionId;
    QList<MonitorLayout> layouts;
    layouts.reserve(qsizetype(pdu->NumMonitors));
    for (UINT32 i = 0; i < pdu->NumMonitors; ++i) {
        const DISPLAY_CONTROL_MONITOR_LAYOUT &m = pdu->Monitors[i];
        layouts.append({m.Flags, m.Width, m.Height});
    }
    // Called on FreeRDP's DISP channel thread; publish on the server's thread.
    QMetaObject::invokeMethod(
        server,
        [server, connectionId, layouts = std::move(layouts)]() mutable {
            if (server->m_connectionId == connectionId) {
                server->monitorLayouts.append(std::move(layouts));
            }
        },
        Qt::QueuedConnection);
    return CHANNEL_RC_OK;
}
#endif

static BOOL accept(freerdp_peer *)
{
    return TRUE;
}

static BOOL logIn(freerdp_peer *peer)
{
    if (const auto &onLogin = reinterpret_cast<PeerContext *>(peer->context)->server->onLogin) {
        onLogin();
    }
    return TRUE;
}

// A certificate for localhost and its key, in one PEM file
static bool writeCertificate(const char *path)
{
    EVP_PKEY *key = EVP_RSA_gen(2048);
    X509 *certificate = X509_new();
    X509_gmtime_adj(X509_getm_notBefore(certificate), 0);
    X509_gmtime_adj(X509_getm_notAfter(certificate), 24 * 60 * 60);
    X509_set_pubkey(certificate, key);
    X509_NAME *name = X509_NAME_new();
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char *>("localhost"), -1, -1, 0);
    X509_set_subject_name(certificate, name);
    X509_set_issuer_name(certificate, name);
    X509_sign(certificate, key, EVP_sha256());

    FILE *file = fopen(path, "w");
    const bool written = file && PEM_write_X509(file, certificate) && PEM_write_PrivateKey(file, key, nullptr, nullptr, 0, nullptr, nullptr);
    if (file) {
        fclose(file);
    }
    X509_NAME_free(name);
    X509_free(certificate);
    EVP_PKEY_free(key);
    return written;
}

FakeRdpServer::FakeRdpServer()
    : m_certificate(QFile::encodeName(m_dir.filePath(QStringLiteral("server.pem"))))
{
#ifdef HAVE_FREERDP_SERVER
    static std::once_flag wtsInit;
    std::call_once(wtsInit, [] {
        WTSRegisterWtsApiFunctionTable(FreeRDP_InitWtsApi());
    });
#endif
    if (!writeCertificate(m_certificate.constData())) {
        qFatal("Cannot create a certificate");
    }
    qputenv("SSL_CERT_FILE", m_certificate); // The certificates OpenSSL trusts

    // FreeRDP before 3.34 sets up its connection types without a lock when they are first used. The client uses them in
    // another thread, so use them all here first: a client that asks for TLS and then hangs up.
    static constexpr unsigned char request[] = {3, 0, 0, 19, 14, 0xe0, 0, 0, 0, 0, 0, 1, 0, 8, 0, 1, 0, 0, 0};
    int sockets[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) != 0 || write(sockets[1], request, sizeof(request)) != sizeof(request)
        || shutdown(sockets[1], SHUT_WR) != 0) {
        qFatal("Cannot create a connection request");
    }
    FakeRdpServer::incomingConnection(sockets[0]);
    m_peer->CheckFileDescriptor(m_peer);
    closeConnection();
    ::close(sockets[1]);

    if (!listen(QHostAddress::LocalHost)) {
        qFatal("Cannot listen: %s", qPrintable(errorString()));
    }
}

FakeRdpServer::~FakeRdpServer()
{
    closeConnection();
}

void FakeRdpServer::disconnectClient(quint32 errorInfo)
{
    freerdp_set_error_info(m_peer->context->rdp, errorInfo);
    if (errorInfo && !freerdp_send_error_info(m_peer->context->rdp)) {
        qFatal("Cannot send the reason for disconnecting");
    }
    closeConnection();
}

void FakeRdpServer::closeConnection()
{
    delete std::exchange(m_notifier, nullptr);
#ifdef HAVE_FREERDP_SERVER
    delete std::exchange(m_cliprdrNotifier, nullptr);
    delete std::exchange(m_vcmNotifier, nullptr);
    if (DispServerContext *disp = std::exchange(m_disp, nullptr)) {
        disp->Close(disp);
        disp_server_context_free(disp);
    }
    if (CliprdrServerContext *cliprdr = std::exchange(m_cliprdr, nullptr)) {
        cliprdr->Close(cliprdr);
        cliprdr_server_context_free(cliprdr);
    }
    if (HANDLE vcm = std::exchange(m_vcm, nullptr)) {
        WTSCloseServer(vcm);
    }
    m_channelsActivated = false;
    m_dispChannelId.reset();
#endif
    freerdp_peer_context_free(m_peer);
    freerdp_peer_free(std::exchange(m_peer, nullptr));
}

void FakeRdpServer::incomingConnection(qintptr socket)
{
    closeConnection();
    keyboardEvents.clear();
    mouseEvents.clear();
#ifdef HAVE_FREERDP_SERVER
    ++m_connectionId;
    m_channelsActivated = false;
    clipboardReady = false;
    clientFormatLists.clear();
    clientDataResponses.clear();
    clientDataRequests.clear();
    dispCreationStatus.reset();
    monitorLayouts.clear();
#endif

    m_peer = freerdp_peer_new(int(socket));
    m_peer->ContextSize = sizeof(PeerContext);
    m_peer->Capabilities = logIn;
    m_peer->PostConnect = accept;
#ifdef HAVE_FREERDP_SERVER
    m_peer->Activate = onActivate;
#else
    m_peer->Activate = activate;
#endif
    if (!freerdp_peer_context_new(m_peer)) {
        qFatal("Cannot create an RDP connection");
    }

    rdpContext *context = m_peer->context;
    reinterpret_cast<PeerContext *>(context)->server = this;
    context->input->KeyboardEvent = recordKey;
    context->input->UnicodeKeyboardEvent = recordText;
    context->input->MouseEvent = recordMouse;
    context->input->ExtendedMouseEvent = recordExtendedMouse;

#ifdef HAVE_FREERDP_SERVER
    if (enableClipboard || enableDisplay) {
        m_vcm = WTSOpenServerA(reinterpret_cast<LPSTR>(context));
        if (!m_vcm || m_vcm == INVALID_HANDLE_VALUE) {
            qFatal("Cannot open WTS virtual channel manager");
        }
        if (enableDisplay) {
            if (!freerdp_settings_set_bool(context->settings, FreeRDP_SupportDynamicChannels, TRUE)) {
                qFatal("Cannot enable dynamic channels");
            }
            WTSVirtualChannelManagerSetDVCCreationCallback(m_vcm, onDvcCreation, this);
        }
    }
#endif

    if (!freerdp_settings_set_pointer_len(context->settings, FreeRDP_RdpServerCertificate, freerdp_certificate_new_from_file(m_certificate.constData()), 1)
        || !freerdp_settings_set_pointer_len(context->settings, FreeRDP_RdpServerRsaKey, freerdp_key_new_from_file(m_certificate.constData()), 1)
        || !m_peer->Initialize(m_peer)) {
        qFatal("Cannot set up an RDP connection");
    }

    if (rejectLogins) {
        QFile accounts(m_dir.filePath(QStringLiteral("accounts"))); // Those that may log in: none
        if (!accounts.open(QFile::WriteOnly)
            || !freerdp_settings_set_string(context->settings, FreeRDP_NtlmSamFile, QFile::encodeName(accounts.fileName()).constData())
            || !freerdp_settings_set_bool(context->settings, FreeRDP_NlaSecurity, TRUE)) {
            qFatal("Cannot set up Network Level Authentication");
        }
    }

    m_notifier = new QSocketNotifier(socket, QSocketNotifier::Read);
    connect(m_notifier, &QSocketNotifier::activated, this, [this] {
        do {
            if (!m_peer->CheckFileDescriptor(m_peer)) {
                m_notifier->setEnabled(false); // The client has disconnected
                return;
            }
        } while (m_peer->HasMoreToRead(m_peer)); // TLS may have taken more from the socket already
#ifdef HAVE_FREERDP_SERVER
        checkVcm();
        checkClipboard();
#endif
    });
}

#ifdef HAVE_FREERDP_SERVER
void FakeRdpServer::activateChannels()
{
    if (!m_vcm) {
        return;
    }
    m_channelsActivated = true;

    if (!m_vcmNotifier) {
        if (const int fd = GetEventFileDescriptor(WTSVirtualChannelManagerGetEventHandle(m_vcm)); fd >= 0) {
            m_vcmNotifier = new QSocketNotifier(fd, QSocketNotifier::Read);
            connect(m_vcmNotifier, &QSocketNotifier::activated, this, &FakeRdpServer::checkVcm);
        }
    }

    if (enableClipboard && !m_cliprdr && WTSVirtualChannelManagerIsChannelJoined(m_vcm, CLIPRDR_SVC_CHANNEL_NAME)) {
        m_cliprdr = cliprdr_server_context_new(m_vcm);
        if (!m_cliprdr) {
            qFatal("Cannot create CLIPRDR server context");
        }
        m_cliprdr->rdpcontext = m_peer->context;
        m_cliprdr->custom = this;
        m_cliprdr->useLongFormatNames = TRUE;
        m_cliprdr->autoInitializationSequence = FALSE;
        m_cliprdr->ClientCapabilities = ::onClientCapabilities;
        m_cliprdr->ClientFormatList = ::onClientFormatList;
        m_cliprdr->ClientFormatDataRequest = ::onClientFormatDataRequest;
        m_cliprdr->ClientFormatDataResponse = ::onClientFormatDataResponse;

        if (m_cliprdr->Open(m_cliprdr) != CHANNEL_RC_OK) {
            qFatal("Cannot open CLIPRDR server channel");
        }

        CLIPRDR_GENERAL_CAPABILITY_SET generalCap = {};
        generalCap.capabilitySetType = CB_CAPSTYPE_GENERAL;
        generalCap.capabilitySetLength = CB_CAPSTYPE_GENERAL_LEN;
        generalCap.version = CB_CAPS_VERSION_2;
        generalCap.generalFlags = CB_USE_LONG_FORMAT_NAMES;

        CLIPRDR_CAPABILITIES capabilities = {};
        capabilities.common.msgType = CB_CLIP_CAPS;
        capabilities.cCapabilitiesSets = 1;
        capabilities.capabilitySets = reinterpret_cast<CLIPRDR_CAPABILITY_SET *>(&generalCap);
        (void)m_cliprdr->ServerCapabilities(m_cliprdr, &capabilities);

        CLIPRDR_MONITOR_READY ready = {};
        ready.common.msgType = CB_MONITOR_READY;
        (void)m_cliprdr->MonitorReady(m_cliprdr, &ready);

        if (const int fd = GetEventFileDescriptor(m_cliprdr->GetEventHandle(m_cliprdr)); fd >= 0) {
            m_cliprdrNotifier = new QSocketNotifier(fd, QSocketNotifier::Read);
            connect(m_cliprdrNotifier, &QSocketNotifier::activated, this, &FakeRdpServer::checkClipboard);
        }
    }

    if (enableDisplay) {
        if (!WTSVirtualChannelManagerOpen(m_vcm)) {
            qFatal("Cannot open virtual channel manager");
        }
    }

    checkVcm();
}

void FakeRdpServer::checkVcm()
{
    if (!m_vcm || !m_channelsActivated) {
        return;
    }

    auto stepVcm = [this] {
        if (!WTSVirtualChannelManagerCheckFileDescriptor(m_vcm)) {
            if (m_vcmNotifier) {
                m_vcmNotifier->setEnabled(false);
            }
            return false;
        }
        return true;
    };

    if (!stepVcm()) {
        return;
    }

    if (enableDisplay && !m_disp && WTSVirtualChannelManagerGetDrdynvcState(m_vcm) == DRDYNVC_STATE_READY) {
        m_disp = disp_server_context_new(m_vcm);
        if (!m_disp) {
            qFatal("Cannot create DISP server context");
        }
        m_disp->rdpcontext = m_peer->context;
        m_disp->custom = this;
        m_disp->MaxNumMonitors = 1;
        m_disp->MaxMonitorAreaFactorA = 8192;
        m_disp->MaxMonitorAreaFactorB = 8192;
        m_disp->ChannelIdAssigned = onDispChannelIdAssigned;
        m_disp->DispMonitorLayout = onDispMonitorLayout;
        if (m_disp->Open(m_disp) != CHANNEL_RC_OK) {
            qFatal("Cannot open DISP server channel");
        }
        stepVcm();
    }
}

void FakeRdpServer::checkClipboard()
{
    if (!m_cliprdr) {
        return;
    }

    HANDLE event = m_cliprdr->GetEventHandle(m_cliprdr);
    if (event && WaitForSingleObject(event, 0) == WAIT_OBJECT_0) {
        if (m_cliprdr->CheckEventHandle(m_cliprdr) != CHANNEL_RC_OK) {
            if (m_cliprdrNotifier) {
                m_cliprdrNotifier->setEnabled(false);
            }
            return;
        }
    }
    checkVcm();
}

bool FakeRdpServer::requestClientClipboardData(quint32 formatId)
{
    if (!m_cliprdr) {
        return false;
    }

    CLIPRDR_FORMAT_DATA_REQUEST request = {};
    request.common.msgType = CB_FORMAT_DATA_REQUEST;
    request.requestedFormatId = formatId;
    const bool ok = m_cliprdr->ServerFormatDataRequest(m_cliprdr, &request) == CHANNEL_RC_OK;
    checkVcm();
    return ok;
}

bool FakeRdpServer::sendServerFormatList(const QList<ClipboardFormat> &formats)
{
    if (!m_cliprdr) {
        return false;
    }

    std::vector<QByteArray> names;
    names.reserve(size_t(formats.size()));
    std::vector<CLIPRDR_FORMAT> wireFormats(size_t(formats.size()));
    for (qsizetype i = 0; i < formats.size(); ++i) {
        wireFormats[size_t(i)].formatId = formats[i].id;
        if (!formats[i].name.isEmpty()) {
            names.push_back(formats[i].name.toUtf8());
            wireFormats[size_t(i)].formatName = names.back().data();
        } else {
            wireFormats[size_t(i)].formatName = nullptr;
        }
    }

    CLIPRDR_FORMAT_LIST list = {};
    list.common.msgType = CB_FORMAT_LIST;
    list.numFormats = UINT32(wireFormats.size());
    list.formats = wireFormats.empty() ? nullptr : wireFormats.data();
    const bool ok = m_cliprdr->ServerFormatList(m_cliprdr, &list) == CHANNEL_RC_OK;
    checkVcm();
    return ok;
}

bool FakeRdpServer::sendDisplayControlCaps()
{
    if (!m_disp) {
        return false;
    }

    const bool ok = m_disp->DisplayControlCaps(m_disp) == CHANNEL_RC_OK;
    checkVcm();
    return ok;
}
#endif
