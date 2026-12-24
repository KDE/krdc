/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef FAKERDPGATEWAY_H
#define FAKERDPGATEWAY_H

#include <QPointer>
#include <QSslServer>
#include <QTcpSocket>

/**
 * An RD Gateway on a free loopback port that accepts every login by default. It uses the HTTP transport of
 * [MS-TSGU]. There is no RDP server behind it, so connections get no further than the gateway.
 *
 * Its certificate is the one that clients in this process trust, so create a FakeRdpServer first.
 */
class FakeRdpGateway : public QSslServer
{
public:
    FakeRdpGateway();

    bool refuseLogins = false;
    /** The message the user has to accept to connect, if not empty. */
    QString consentMessage;
    /** Whether the client went on after the consent message. */
    bool consented = false;
    /** Whether the client answered a request that comes right after a service message. */
    bool answeredAfterMessage = false;

private:
    void readRequest(QTcpSocket *socket);
    void readPackets();
    void handlePacket(quint16 type);
    void sendPacket(quint16 type, const QByteArray &body);

    QPointer<QTcpSocket> m_in; // From the client
    QPointer<QTcpSocket> m_out; // To the client
};

#endif
