/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "fakerdpgateway.h"

#include <QFile>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QtEndian>

// [MS-TSGU] 2.2.10.2.1.1: HTTP_PACKET_TYPE
enum PacketType : quint16 {
    HandshakeRequest = 0x1,
    HandshakeResponse = 0x2,
    TunnelCreate = 0x4,
    TunnelResponse = 0x5,
    TunnelAuth = 0x6,
    TunnelAuthResponse = 0x7,
    ChannelCreate = 0x8,
    ChannelResponse = 0x9,
    ServiceMessage = 0xb,
    KeepAlive = 0xd,
};

template<typename T>
static QByteArray bytes(T value)
{
    value = qToLittleEndian(value);
    return QByteArray(reinterpret_cast<const char *>(&value), sizeof(value));
}

// HTTP_UNICODE_STRING, with the terminating null that Windows sends
static QByteArray unicodeString(const QString &string)
{
    QByteArray data;
    for (const QChar c : string) {
        data += bytes(quint16(c.unicode()));
    }
    data += bytes(quint16(0));
    return bytes(quint16(data.size())) + data;
}

FakeRdpGateway::FakeRdpGateway()
{
    QFile file(qEnvironmentVariable("SSL_CERT_FILE"));
    if (!file.open(QFile::ReadOnly)) {
        qFatal("Cannot read the certificate");
    }
    const QByteArray pem = file.readAll();
    QSslConfiguration configuration = sslConfiguration();
    configuration.setLocalCertificate(QSslCertificate(pem));
    configuration.setPrivateKey(QSslKey(pem, QSsl::Rsa));
    setSslConfiguration(configuration);

    connect(this, &QTcpServer::pendingConnectionAvailable, this, [this] {
        QTcpSocket *socket = nextPendingConnection();
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
            readRequest(socket);
        });
        readRequest(socket);
    });

    if (!listen(QHostAddress::LocalHost)) {
        qFatal("Cannot listen: %s", qPrintable(errorString()));
    }
}

void FakeRdpGateway::readRequest(QTcpSocket *socket)
{
    if (socket == m_in) {
        readPackets();
        return;
    }

    const QByteArray waiting = socket->peek(socket->bytesAvailable());
    const qsizetype end = waiting.indexOf("\r\n\r\n");
    if (end < 0) {
        return;
    }
    const QByteArray request = socket->read(end + 4);
    if (refuseLogins) {
        socket->write("HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n");
    } else if (request.startsWith("RDG_OUT_DATA")) {
        m_out = socket;
        socket->write("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n0123456789"); // Random data comes first
    } else if (!request.toLower().contains("transfer-encoding: chunked")) {
        socket->write("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n");
    } else {
        m_in = socket;
        readPackets();
    }
}

// The client sends each packet in a chunk of its own.
void FakeRdpGateway::readPackets()
{
    while (true) {
        const QByteArray waiting = m_in->peek(m_in->bytesAvailable());
        const qsizetype lineEnd = waiting.indexOf("\r\n");
        const qsizetype size = waiting.first(std::max<qsizetype>(lineEnd, 0)).toInt(nullptr, 16);
        if (lineEnd < 0 || waiting.size() < lineEnd + 2 + size + 2) {
            return;
        }
        const QByteArray packet = m_in->read(lineEnd + 2 + size + 2).mid(lineEnd + 2, size);
        handlePacket(qFromLittleEndian<quint16>(packet.constData()));
    }
}

void FakeRdpGateway::handlePacket(quint16 type)
{
    static const QByteArray success = bytes(quint32(0));
    static const QByteArray noFields = bytes(quint32(0)); // And a reserved field

    switch (type) {
    case HandshakeRequest:
        sendPacket(HandshakeResponse, success + bytes(quint16(1)) + bytes(quint32(0)));
        break;
    case TunnelCreate: {
        const QByteArray version = bytes(quint16(1));
        static constexpr quint32 HasConsentMessage = 0x10;
        sendPacket(TunnelResponse, version + success + (consentMessage.isEmpty() ? noFields : bytes(HasConsentMessage) + unicodeString(consentMessage)));
        break;
    }
    case TunnelAuth:
        consented = true;
        sendPacket(TunnelAuthResponse, success + noFields);
        break;
    case ChannelCreate:
        sendPacket(ChannelResponse, success + noFields);
        sendPacket(ServiceMessage, unicodeString(QStringLiteral("Restart at noon")));
        sendPacket(KeepAlive, {});
        break;
    case KeepAlive:
        answeredAfterMessage = true;
        break;
    default:
        break;
    }
}

void FakeRdpGateway::sendPacket(quint16 type, const QByteArray &body)
{
    if (m_out) {
        m_out->write(bytes(quint32(type)) + bytes(quint32(8 + body.size())) + body);
    }
}
