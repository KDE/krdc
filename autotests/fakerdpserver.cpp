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
    incomingConnection(sockets[0]);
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

void FakeRdpServer::closeConnection()
{
    delete std::exchange(m_notifier, nullptr);
    freerdp_peer_context_free(m_peer);
    freerdp_peer_free(std::exchange(m_peer, nullptr));
}

void FakeRdpServer::incomingConnection(qintptr socket)
{
    closeConnection();
    keyboardEvents.clear();
    mouseEvents.clear();

    m_peer = freerdp_peer_new(int(socket));
    m_peer->ContextSize = sizeof(PeerContext);
    m_peer->Capabilities = logIn;
    m_peer->PostConnect = accept;
    m_peer->Activate = activate;
    if (!freerdp_peer_context_new(m_peer)) {
        qFatal("Cannot create an RDP connection");
    }

    rdpContext *context = m_peer->context;
    reinterpret_cast<PeerContext *>(context)->server = this;
    context->input->KeyboardEvent = recordKey;
    context->input->UnicodeKeyboardEvent = recordText;
    context->input->MouseEvent = recordMouse;
    context->input->ExtendedMouseEvent = recordExtendedMouse;

    if (!freerdp_settings_set_pointer_len(context->settings, FreeRDP_RdpServerCertificate, freerdp_certificate_new_from_file(m_certificate.constData()), 1)
        || !freerdp_settings_set_pointer_len(context->settings, FreeRDP_RdpServerRsaKey, freerdp_key_new_from_file(m_certificate.constData()), 1)
        || !m_peer->Initialize(m_peer)) {
        qFatal("Cannot set up an RDP connection");
    }

    m_notifier = new QSocketNotifier(socket, QSocketNotifier::Read);
    connect(m_notifier, &QSocketNotifier::activated, this, [this] {
        do {
            if (!m_peer->CheckFileDescriptor(m_peer)) {
                m_notifier->setEnabled(false); // The client has disconnected
                return;
            }
        } while (m_peer->HasMoreToRead(m_peer)); // TLS may have taken more from the socket already
    });
}
