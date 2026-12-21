/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef FAKESSHSERVER_H
#define FAKESSHSERVER_H

#include <QByteArray>
#include <QList>
#include <QMutex>
#include <QString>

#include <libssh/libssh.h>

#include <atomic>
#include <thread>

/**
 * An in-process loopback SSH server on a kernel-assigned port for autotests.
 *
 * It runs in a background thread so blocking calls on the test thread (such as
 * SshTunnelThread::~SshTunnelThread()) cannot stall the server. It accepts
 * password authentication for user "testuser" with password "secret", supports
 * host key rotation, and forwards direct-tcpip channels to loopback ports.
 */
class FakeSshServer
{
public:
    struct ForwardTarget {
        QString host;
        int port = 0;

        bool operator==(const ForwardTarget &) const = default;
    };

    FakeSshServer();
    ~FakeSshServer();

    FakeSshServer(const FakeSshServer &) = delete;
    FakeSshServer &operator=(const FakeSshServer &) = delete;

    quint16 port() const;
    QString hostKeyFingerprint() const;
    QByteArray knownHostsEntry(const QString &host) const;
    void regenerateHostKey();

    int acceptedSessions() const;
    int activeSessions() const;
    QList<ForwardTarget> forwardedTargets() const;

private:
    void run();

    int m_listenFd = -1;
    int m_listenFd6 = -1;
    int m_wakePipe[2] = {-1, -1};
    quint16 m_port = 0;

    mutable QMutex m_mutex;
    ssh_key m_hostKey = nullptr;
    QString m_hostKeyFingerprint;
    QByteArray m_hostPublicKeyBase64;
    QList<ForwardTarget> m_forwardedTargets;

    std::atomic_bool m_stop{false};
    std::atomic_int m_acceptedSessions{0};
    std::atomic_int m_activeSessions{0};
    std::thread m_thread;
};

#endif
