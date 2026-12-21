/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef FAKERDPSERVER_H
#define FAKERDPSERVER_H

#include <QStringList>
#include <QTcpServer>
#include <QTemporaryDir>

#include <freerdp/peer.h>

#include <functional>

class QSocketNotifier;

/**
 * An RDP server on a free loopback port that records the input events it receives. It runs in
 * the event loop of the thread that creates it, and serves one connection at a time.
 *
 * It needs TLS: without it, FreeRDP 3 clients can lose the connection when they send input from
 * another thread than the one that reads. Clients in this process trust its certificate, which is
 * for localhost.
 */
class FakeRdpServer : public QTcpServer
{
public:
    FakeRdpServer();
    ~FakeRdpServer() override;

    /** Those of the latest connection in the order received, such as "key 1e down" (hexadecimal scan code) or "text U+0061 up" (UTF-16 code unit). */
    QStringList keyboardEvents;
    /** Pointer and wheel events of the latest connection in the order received, such as "ptr 9000 100,50" or "ext 8001 100,50". */
    QStringList mouseEvents;
    /** The Windows keyboard layout ID the client announced. */
    quint32 keyboardLayout = 0;
    /** Called when a client has logged in, while it waits for the server to set up the session. */
    std::function<void()> onLogin;

protected:
    void incomingConnection(qintptr socket) override;

private:
    void closeConnection();

    const QTemporaryDir m_dir;
    const QByteArray m_certificate;
    freerdp_peer *m_peer = nullptr;
    QSocketNotifier *m_notifier = nullptr;
};

#endif
