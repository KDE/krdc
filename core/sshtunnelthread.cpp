/*
    SPDX-FileCopyrightText: 2018 Klarälvdalens Datakonsult AB, a KDAB Group company <info@kdab.com>
    Work sponsored by the LiMux project of the city of Munich

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "sshtunnelthread.h"
#include "krdc_debug.h"

#include <KLocalizedString>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <unistd.h>

#include <cerrno>
#include <memory>
#include <sys/socket.h>
#include <vector>

#include <QDebug>
#include <QMutex>

static QString serverFingerprint(ssh_session session)
{
    ssh_key publicKey = nullptr;
    if (ssh_get_server_publickey(session, &publicKey) != SSH_OK) {
        return {};
    }
    const std::unique_ptr<ssh_key_struct, decltype(&ssh_key_free)> key(publicKey, ssh_key_free);

    unsigned char *hash = nullptr;
    size_t hashLength = 0;
    if (ssh_get_publickey_hash(key.get(), SSH_PUBLICKEY_HASH_SHA256, &hash, &hashLength) != SSH_OK) {
        return {};
    }
    const std::unique_ptr<char, decltype(&ssh_string_free_char)> fingerprint(ssh_get_fingerprint_hash(SSH_PUBLICKEY_HASH_SHA256, hash, hashLength),
                                                                             ssh_string_free_char);
    ssh_clean_pubkey_hash(&hash);
    return QString::fromLatin1(fingerprint.get());
}

SshTunnelThread::SshTunnelThread(const QByteArray &host, int port, int tunnelPort, int sshPort, const QByteArray &sshUserName, bool loopback)
    : m_host(host)
    , m_port(port)
    , m_tunnelPort(tunnelPort)
    , m_sshPort(sshPort)
    , m_sshUserName(sshUserName)
    , m_loopback(loopback)
    , m_stop_thread(false)
{
}

SshTunnelThread::~SshTunnelThread()
{
    m_stop_thread = true;
    // Closing the connection must also wake a thread waiting for the dialog.
    m_hostKeyConfirmation.release();
    wait();
}

int SshTunnelThread::tunnelPort() const
{
    return m_tunnelPort;
}

QString SshTunnelThread::password() const
{
    return m_password;
}

// This is called by the main thread, but from a slot connected to our signal via BlockingQueuedConnection
// so this is safe even without a mutex, the semaphore in BlockingQueuedConnection takes care of the synchronization.
void SshTunnelThread::setPassword(const QString &password, PasswordOrigin origin)
{
    m_password = password;
    m_passwordOrigin = origin;
}

// This is called by the main thread, but from a slot connected to our signal via BlockingQueuedConnection
// so this is safe even without a mutex, the semaphore in BlockingQueuedConnection takes care of the synchronization.
void SshTunnelThread::userCanceledPasswordRequest()
{
    m_passwordRequestCanceledByUser = true;
}

void SshTunnelThread::acceptHostKey()
{
    m_hostKeyConfirmation.release();
}

bool SshTunnelThread::connectToServer(ssh_session session)
{
    if (m_stop_thread) {
        return false;
    }
    if (ssh_connect(session) == SSH_OK) {
        return !m_stop_thread;
    }
    Q_EMIT errorMessage(i18n("Error connecting to %1: %2", QString::fromUtf8(m_host), QString::fromLocal8Bit(ssh_get_error(session))), Failure::Connect);
    return false;
}

bool SshTunnelThread::verifyHostKey(ssh_session session)
{
    const auto isUnknown = [](ssh_known_hosts_e status) {
        return status == SSH_KNOWN_HOSTS_UNKNOWN || status == SSH_KNOWN_HOSTS_NOT_FOUND;
    };

    auto status = ssh_session_is_known_server(session);
    if (isUnknown(status)) {
        const QString fingerprint = serverFingerprint(session);
        if (fingerprint.isEmpty()) {
            Q_EMIT errorMessage(i18n("Could not read the SSH server's host key fingerprint."), Failure::HostKey);
            return false;
        }

        // The server can close an unauthenticated session while the user checks the fingerprint.
        ssh_disconnect(session);
        Q_EMIT hostKeyConfirmationRequested(QString::fromUtf8(m_host), m_sshPort, fingerprint);
        m_hostKeyConfirmation.acquire();
        if (!connectToServer(session)) {
            return false;
        }

        const QString confirmedFingerprint = serverFingerprint(session);
        if (confirmedFingerprint.isEmpty()) {
            Q_EMIT errorMessage(i18n("Could not read the SSH server's host key fingerprint."), Failure::HostKey);
            return false;
        }
        if (confirmedFingerprint != fingerprint) {
            Q_EMIT errorMessage(i18n("The SSH server presented a different host key after confirmation. Verify the change with the server administrator."),
                                Failure::HostKey);
            return false;
        }

        // Another tunnel may have registered a key while the dialog was open.
        static QMutex knownHostsMutex;
        const QMutexLocker lock(&knownHostsMutex);
        if (m_stop_thread) {
            return false;
        }
        status = ssh_session_is_known_server(session);
        if (isUnknown(status)) {
            if (ssh_session_update_known_hosts(session) == SSH_OK) {
                return true;
            }
            Q_EMIT errorMessage(i18n("Could not save the SSH host key to the known hosts file: %1", QString::fromUtf8(ssh_get_error(session))),
                                Failure::HostKey);
            return false;
        }
    }

    if (status == SSH_KNOWN_HOSTS_OK) {
        return true;
    }
    if (status == SSH_KNOWN_HOSTS_CHANGED || status == SSH_KNOWN_HOSTS_OTHER) {
        Q_EMIT errorMessage(i18n("The SSH server presented a different host key than the one on record. Verify the change with the server administrator."),
                            Failure::HostKey);
    } else {
        Q_EMIT errorMessage(i18n("Could not check the SSH host key: %1", QString::fromUtf8(ssh_get_error(session))), Failure::HostKey);
    }
    return false;
}

void SshTunnelThread::run()
{
    struct CleanupHelper {
        int server_sock = -1;
        ssh_session session = nullptr;
        ssh_event event = nullptr;

        ~CleanupHelper()
        {
            // the ssh functions just return if the param is null
            if (event) {
                ssh_event_remove_session(event, session);
                ssh_event_free(event);
            }
            if (server_sock != -1) {
                close(server_sock);
            }
            ssh_disconnect(session);
            ssh_free(session);
        }
    };

    CleanupHelper cleanup;

    ssh_session session = ssh_new();
    if (session == nullptr)
        return;

    cleanup.session = session;

    ssh_options_set(session, SSH_OPTIONS_HOST, m_host.constData());
    ssh_options_set(session, SSH_OPTIONS_USER, m_sshUserName.constData());
    ssh_options_set(session, SSH_OPTIONS_PORT, &m_sshPort);

    if (!connectToServer(session) || !verifyHostKey(session) || m_stop_thread) {
        return;
    }

    // First try authenticating via ssh agent
    int res = ssh_userauth_agent(session, nullptr);

    m_passwordRequestCanceledByUser = false;
    if (res != SSH_AUTH_SUCCESS) {
        // If ssh agent didn't work, try with password
        Q_EMIT passwordRequest(NoFlags); // This calls blockingly to the main thread which will call setPassword
        if (m_passwordRequestCanceledByUser) {
            return;
        }
        res = ssh_userauth_password(session, nullptr, m_password.toUtf8().constData());

        // If password didn't work but came from the wallet, ask the user for the password
        if (res != SSH_AUTH_SUCCESS && m_passwordOrigin == PasswordFromWallet) {
            Q_EMIT passwordRequest(IgnoreWallet); // This calls blockingly to the main thread which will call setPassword
            if (m_passwordRequestCanceledByUser) {
                return;
            }
            res = ssh_userauth_password(session, nullptr, m_password.toUtf8().constData());
        }
    }

    if (res != SSH_AUTH_SUCCESS) {
        Q_EMIT errorMessage(i18n("Error authenticating with password: %1", QString::fromLocal8Bit(ssh_get_error(session))), Failure::Authentication);
        return;
    }

    const int server_sock = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (server_sock == -1) {
        Q_EMIT errorMessage(i18n("Error creating tunnel socket"), Failure::LocalSocket);
        return;
    }

    cleanup.server_sock = server_sock;

    // so that we can bind more than once in case more than one tunnel is used
    int sockopt = 1;
    setsockopt(server_sock, SOL_SOCKET, SO_REUSEADDR, &sockopt, sizeof(sockopt));

    {
        // bind the server socket
        struct sockaddr_in sin;
        sin.sin_family = AF_INET;
        sin.sin_port = htons(m_tunnelPort);
        sin.sin_addr.s_addr = inet_addr("127.0.0.1");

        if (bind(server_sock, (struct sockaddr *)&sin, sizeof sin) == -1) {
            Q_EMIT errorMessage(i18n("Error creating tunnel socket"), Failure::LocalSocket);
            return;
        }

        if (m_tunnelPort == 0) {
            socklen_t sin_len = sizeof sin;
            if (getsockname(server_sock, (struct sockaddr *)&sin, &sin_len) == -1) {
                Q_EMIT errorMessage(i18n("Error creating tunnel socket"), Failure::LocalSocket);
                return;
            }
            m_tunnelPort = ntohs(sin.sin_port);
        }
    }

    if (listen(server_sock, SOMAXCONN) == -1) {
        Q_EMIT errorMessage(i18n("Error creating tunnel socket"), Failure::LocalSocket);
        return;
    }

    if (m_stop_thread) {
        return;
    }

    // All channels share one SSH session, owned exclusively by this thread.
    // Nonblocking operations prevent one slow connection from stalling the others.
    ssh_set_blocking(session, 0);
    cleanup.event = ssh_event_new();
    if (!cleanup.event || ssh_event_add_session(cleanup.event, session) != SSH_OK) {
        Q_EMIT errorMessage(i18n("Error creating tunnel socket"), Failure::LocalSocket);
        return;
    }

    struct ForwardedConnection {
        int socket = -1;
        ssh_channel channel = nullptr;
        bool opened = false;
        bool localEof = false;
        bool eofSent = false;
        bool remoteEof = false;
        QByteArray toRemote;
        QByteArray toLocal;

        ~ForwardedConnection()
        {
            ssh_channel_free(channel);
            if (socket != -1)
                close(socket);
        }
    };
    // Destroy channels before the session in CleanupHelper.
    std::vector<std::unique_ptr<ForwardedConnection>> connections;
    const char *remoteHost = m_loopback ? "127.0.0.1" : m_host.constData();
    bool madeProgress = false;
    Q_EMIT listenReady();

    while (!m_stop_thread && ssh_is_connected(session)) {
        std::vector<pollfd> sockets;
        sockets.push_back({server_sock, POLLIN, 0});
        const short sshEvents = POLLIN | ((ssh_get_poll_flags(session) & SSH_WRITE_PENDING) ? POLLOUT : 0);
        sockets.push_back({ssh_get_fd(session), sshEvents, 0});
        for (const auto &connection : connections) {
            short events = 0;
            if (connection->opened && !connection->localEof && connection->toRemote.isEmpty())
                events |= POLLIN;
            if (!connection->toLocal.isEmpty())
                events |= POLLOUT;
            // Ignore sockets with no work until SSH makes progress (including
            // sockets with a persistent POLLHUP while buffered data is drained).
            sockets.push_back({events ? connection->socket : -1, events, 0});
        }

        res = poll(sockets.data(), sockets.size(), madeProgress ? 0 : 200);
        madeProgress = false;
        if (res < 0) {
            if (errno == EINTR)
                continue;
            qCDebug(KRDC) << "Error polling tunnel sockets";
            break;
        }
        if (m_stop_thread)
            break;
        if (ssh_event_dopoll(cleanup.event, 0) == SSH_ERROR)
            break;

        // Accept one connection per iteration so incoming clients cannot starve
        // existing channels. SPICE opens separate TCP connections on this port.
        if (sockets[0].revents & POLLIN) {
            const int client = accept(server_sock, nullptr, nullptr);
            if (client >= 0) {
                auto connection = std::make_unique<ForwardedConnection>();
                connection->socket = client;
                const int flags = fcntl(client, F_GETFL, 0);
                if (flags != -1 && fcntl(client, F_SETFL, flags | O_NONBLOCK) != -1) {
                    connection->channel = ssh_channel_new(session);
                    if (connection->channel)
                        connections.push_back(std::move(connection));
                }
                madeProgress = true;
            } else if (errno != EAGAIN && errno != EINTR) {
                qCDebug(KRDC) << "Error on tunnel socket accept";
                break;
            }
        }

        for (auto it = connections.begin(); it != connections.end();) {
            auto &connection = **it;
            bool error = false;
            if (!connection.opened) {
                res = ssh_channel_open_forward(connection.channel, remoteHost, m_port, "127.0.0.1", 0);
                if (res == SSH_AGAIN) {
                    ++it;
                    continue;
                }
                if (res != SSH_OK) {
                    qCDebug(KRDC) << "SSH channel open error" << ssh_get_error(session);
                    it = connections.erase(it);
                    continue;
                }
                connection.opened = true;
                madeProgress = true;
            }

            // Bound each direction's pending data and perform at most one read
            // and write per channel per iteration for fairness and backpressure.
            char buffer[40960];
            if (!connection.localEof && connection.toRemote.isEmpty()) {
                const int count = read(connection.socket, buffer, sizeof buffer);
                if (count > 0) {
                    connection.toRemote.append(buffer, count);
                    madeProgress = true;
                } else if (count == 0) {
                    connection.localEof = true;
                } else if (errno != EAGAIN && errno != EINTR) {
                    error = true;
                }
            }
            if (!error && !connection.toRemote.isEmpty()) {
                const int count = ssh_channel_write(connection.channel, connection.toRemote.constData(), connection.toRemote.size());
                if (count > 0) {
                    connection.toRemote.remove(0, count);
                    madeProgress = true;
                } else if (count != 0 && count != SSH_AGAIN) {
                    error = true;
                }
            }
            if (!error && connection.localEof && connection.toRemote.isEmpty() && !connection.eofSent) {
                res = ssh_channel_send_eof(connection.channel);
                if (res == SSH_OK) {
                    connection.eofSent = true;
                    madeProgress = true;
                } else if (res != SSH_AGAIN) {
                    error = true;
                }
            }
            if (!error && !connection.remoteEof && connection.toLocal.isEmpty()) {
                const int count = ssh_channel_read_nonblocking(connection.channel, buffer, sizeof buffer, 0);
                if (count > 0) {
                    connection.toLocal.append(buffer, count);
                    madeProgress = true;
                } else if (count == SSH_EOF || (count == 0 && ssh_channel_is_eof(connection.channel))) {
                    connection.remoteEof = true;
                    shutdown(connection.socket, SHUT_WR);
                    madeProgress = true;
                } else if (count == SSH_ERROR) {
                    error = true;
                }
            }
            if (!error && !connection.toLocal.isEmpty()) {
                const int count = send(connection.socket, connection.toLocal.constData(), connection.toLocal.size(), MSG_NOSIGNAL);
                if (count > 0) {
                    connection.toLocal.remove(0, count);
                    madeProgress = true;
                } else if (count == 0 || (errno != EAGAIN && errno != EINTR)) {
                    error = true;
                }
            }
            if (error || (connection.remoteEof && connection.toLocal.isEmpty() && (connection.eofSent || ssh_channel_is_closed(connection.channel)))) {
                if (error)
                    qCDebug(KRDC) << "Error forwarding tunnel connection" << ssh_get_error(session);
                it = connections.erase(it);
            } else {
                ++it;
            }
        }
    }
}
