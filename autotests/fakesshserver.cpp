/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "fakesshserver.h"

#include <QCryptographicHash>
#include <QMutexLocker>

#include <libssh/callbacks.h>
#include <libssh/server.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <functional>
#include <list>
#include <memory>
#include <vector>

namespace
{

ssh_key generateEd25519Key()
{
    ssh_key key = nullptr;
#if defined(LIBSSH_VERSION_MAJOR) && (LIBSSH_VERSION_MAJOR > 0 || LIBSSH_VERSION_MINOR >= 12)
    const int rc = ssh_pki_generate_key(SSH_KEYTYPE_ED25519, nullptr, &key);
#else
    const int rc = ssh_pki_generate(SSH_KEYTYPE_ED25519, 0, &key);
#endif
    if (rc != SSH_OK || !key) {
        qFatal("Cannot generate SSH host key");
    }
    return key;
}

QByteArray exportPublicKeyBase64(ssh_key key)
{
    char *b64 = nullptr;
    if (ssh_pki_export_pubkey_base64(key, &b64) != SSH_OK || !b64) {
        qFatal("Cannot export SSH public key");
    }
    const QByteArray result(b64);
    ssh_string_free_char(b64);
    return result;
}

// Compute the OpenSSH SHA256 fingerprint directly from the wire-format public key blob.
QString computeFingerprint(const QByteArray &publicKeyBase64)
{
    const QByteArray wireKey = QByteArray::fromBase64(publicKeyBase64);
    const QByteArray digest = QCryptographicHash::hash(wireKey, QCryptographicHash::Sha256);
    return QStringLiteral("SHA256:") + QString::fromLatin1(digest.toBase64(QByteArray::OmitTrailingEquals));
}

bool hasBit(int value, unsigned int mask)
{
    return (static_cast<unsigned int>(value) & mask) != 0U;
}

bool setNonBlocking(int fd)
{
    const int flags = fcntl(fd, F_GETFL, 0);
    return flags != -1 && fcntl(fd, F_SETFL, static_cast<int>(static_cast<unsigned int>(flags) | static_cast<unsigned int>(O_NONBLOCK))) != -1;
}

struct ForwardedChannel {
    ssh_channel channel = nullptr;
    ssh_channel_callbacks_struct callbacks{};
    int targetFd = -1;
    bool connecting = false;
    bool channelEof = false;
    bool channelClosed = false;
    bool targetShutdownWr = false;
    bool targetEof = false;
    bool eofSentToChannel = false;
    QByteArray toTarget;
    QByteArray toChannel;

    ~ForwardedChannel()
    {
        if (channel) {
            if (!channelClosed) {
                ssh_channel_close(channel);
            }
            ssh_remove_channel_callbacks(channel, &callbacks);
            ssh_channel_free(channel);
        }
        if (targetFd != -1) {
            close(targetFd);
        }
    }
};

struct ClientSession {
    ssh_bind bind = nullptr;
    ssh_session session = nullptr;
    ssh_event event = nullptr;
    ssh_server_callbacks_struct callbacks{};
    bool kexDone = false;
    // A list, as libssh may call onMessage() while run() loops over the channels
    std::list<std::unique_ptr<ForwardedChannel>> channels;

    std::function<void(const QString &, int)> recordForward;

    ~ClientSession()
    {
        channels.clear();
        if (event) {
            ssh_event_remove_session(event, session);
            ssh_event_free(event);
        }
        if (session) {
            ssh_disconnect(session);
            ssh_free(session);
        }
        if (bind) {
            ssh_bind_free(bind);
        }
    }
};

int onChannelData(ssh_session, ssh_channel, void *data, uint32_t len, int, void *userdata)
{
    auto *forwarded = static_cast<ForwardedChannel *>(userdata);
    forwarded->toTarget.append(static_cast<const char *>(data), static_cast<qsizetype>(len));
    return static_cast<int>(len);
}

void onChannelEof(ssh_session, ssh_channel, void *userdata)
{
    static_cast<ForwardedChannel *>(userdata)->channelEof = true;
}

void onChannelClose(ssh_session, ssh_channel, void *userdata)
{
    static_cast<ForwardedChannel *>(userdata)->channelClosed = true;
}

int onAuthPassword(ssh_session, const char *user, const char *password, void *)
{
    if (user && password && std::strcmp(user, "testuser") == 0 && std::strcmp(password, "secret") == 0) {
        return SSH_AUTH_SUCCESS;
    }
    return SSH_AUTH_DENIED;
}

ssh_channel openDirectTcpip(ssh_session session, const char *destHost, int destPort, ClientSession *client)
{
    const QString host = QString::fromUtf8(destHost ? destHost : "");
    client->recordForward(host, destPort);

    if (host != QLatin1String("127.0.0.1") && host != QLatin1String("localhost")) {
        return nullptr;
    }

    const int targetFd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (targetFd == -1) {
        return nullptr;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(destPort));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    const int rc = connect(targetFd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr));
    if (rc == -1 && errno != EINPROGRESS) {
        close(targetFd);
        return nullptr;
    }

    ssh_channel channel = ssh_channel_new(session);
    if (!channel) {
        close(targetFd);
        return nullptr;
    }

    auto forwarded = std::make_unique<ForwardedChannel>();
    forwarded->channel = channel;
    forwarded->targetFd = targetFd;
    forwarded->connecting = (rc == -1);
    forwarded->callbacks.userdata = forwarded.get();
    forwarded->callbacks.channel_data_function = onChannelData;
    forwarded->callbacks.channel_eof_function = onChannelEof;
    forwarded->callbacks.channel_close_function = onChannelClose;
    ssh_callbacks_init(&forwarded->callbacks);
    ssh_set_channel_callbacks(channel, &forwarded->callbacks);

    client->channels.push_back(std::move(forwarded));
    return channel;
}

int onMessage(ssh_session session, ssh_message msg, void *userdata)
{
    if (ssh_message_type(msg) != SSH_REQUEST_CHANNEL_OPEN || ssh_message_subtype(msg) != SSH_CHANNEL_DIRECT_TCPIP) {
        return 1;
    }

    auto *client = static_cast<ClientSession *>(userdata);
    const char *destHost = ssh_message_channel_request_open_destination(msg);
    const int destPort = ssh_message_channel_request_open_destination_port(msg);
    if (ssh_channel channel = openDirectTcpip(session, destHost, destPort, client)) {
        if (ssh_message_channel_request_open_reply_accept_channel(msg, channel) == SSH_OK) {
            return 0;
        }
        client->channels.pop_back();
    }
    ssh_message_reply_default(msg);
    return 0;
}

} // namespace

FakeSshServer::FakeSshServer()
{
    static const int sshInitialized = ssh_init();
    Q_UNUSED(sshInitialized);

    m_hostKey = generateEd25519Key();
    m_hostPublicKeyBase64 = exportPublicKeyBase64(m_hostKey);
    m_hostKeyFingerprint = computeFingerprint(m_hostPublicKeyBase64);

    if (pipe(m_wakePipe) != 0 || !setNonBlocking(m_wakePipe[0]) || !setNonBlocking(m_wakePipe[1])) {
        qFatal("Cannot create wake pipe");
    }

    // Bind 127.0.0.1 on an ephemeral port and also bind ::1 on the same port when IPv6 is available
    // so connecting to "localhost" works whether getaddrinfo prefers IPv6 or IPv4.
    for (int attempt = 0; attempt < 5; ++attempt) {
        const int fd4 = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
        if (fd4 == -1) {
            qFatal("Cannot create SSH server socket");
        }

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = 0;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(fd4, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == -1) {
            qFatal("Cannot bind SSH server socket: %s", std::strerror(errno));
        }

        socklen_t len = sizeof(addr);
        if (getsockname(fd4, reinterpret_cast<sockaddr *>(&addr), &len) == -1) {
            qFatal("Cannot read SSH server port");
        }
        const quint16 candidatePort = ntohs(addr.sin_port);

        if (listen(fd4, SOMAXCONN) == -1) {
            qFatal("Cannot listen on SSH server socket: %s", std::strerror(errno));
        }

        const int fd6 = socket(AF_INET6, SOCK_STREAM | SOCK_NONBLOCK, 0);
        if (fd6 != -1) {
            const int v6only = 1;
            setsockopt(fd6, IPPROTO_IPV6, IPV6_V6ONLY, &v6only, sizeof(v6only));
            sockaddr_in6 addr6{};
            addr6.sin6_family = AF_INET6;
            addr6.sin6_port = htons(candidatePort);
            addr6.sin6_addr = in6addr_loopback;
            if (bind(fd6, reinterpret_cast<sockaddr *>(&addr6), sizeof(addr6)) == 0 && listen(fd6, SOMAXCONN) == 0) {
                m_listenFd = fd4;
                m_listenFd6 = fd6;
                m_port = candidatePort;
                break;
            }
            const int bindErr = errno;
            close(fd6);
            if (bindErr == EADDRINUSE && attempt < 4) {
                close(fd4);
                continue;
            }
        }

        m_listenFd = fd4;
        m_port = candidatePort;
        break;
    }

    m_thread = std::thread(&FakeSshServer::run, this);
}

FakeSshServer::~FakeSshServer()
{
    m_stop = true;
    const char wake = 1;
    if (m_wakePipe[1] != -1) {
        const ssize_t ignored = write(m_wakePipe[1], &wake, 1);
        Q_UNUSED(ignored);
    }
    if (m_thread.joinable()) {
        m_thread.join();
    }
    if (m_listenFd != -1) {
        close(m_listenFd);
    }
    if (m_listenFd6 != -1) {
        close(m_listenFd6);
    }
    if (m_wakePipe[0] != -1) {
        close(m_wakePipe[0]);
    }
    if (m_wakePipe[1] != -1) {
        close(m_wakePipe[1]);
    }
    if (m_hostKey) {
        ssh_key_free(m_hostKey);
    }
}

quint16 FakeSshServer::port() const
{
    return m_port;
}

QString FakeSshServer::hostKeyFingerprint() const
{
    QMutexLocker lock(&m_mutex);
    return m_hostKeyFingerprint;
}

QByteArray FakeSshServer::knownHostsEntry(const QString &host) const
{
    QMutexLocker lock(&m_mutex);
    return '[' + host.toUtf8() + "]:" + QByteArray::number(m_port) + " ssh-ed25519 " + m_hostPublicKeyBase64 + '\n';
}

void FakeSshServer::regenerateHostKey()
{
    ssh_key newKey = generateEd25519Key();
    const QByteArray newPubKey = exportPublicKeyBase64(newKey);
    const QString newFingerprint = computeFingerprint(newPubKey);
    QMutexLocker lock(&m_mutex);
    ssh_key_free(m_hostKey);
    m_hostKey = newKey;
    m_hostPublicKeyBase64 = newPubKey;
    m_hostKeyFingerprint = newFingerprint;
}

int FakeSshServer::acceptedSessions() const
{
    return m_acceptedSessions.load();
}

int FakeSshServer::activeSessions() const
{
    return m_activeSessions.load();
}

QList<FakeSshServer::ForwardTarget> FakeSshServer::forwardedTargets() const
{
    QMutexLocker lock(&m_mutex);
    return m_forwardedTargets;
}

void FakeSshServer::run()
{
    std::vector<std::unique_ptr<ClientSession>> sessions;
    bool madeProgress = false;

    while (!m_stop) {
        std::vector<pollfd> fds;
        fds.push_back({m_wakePipe[0], POLLIN, 0});
        fds.push_back({m_listenFd, POLLIN, 0});
        fds.push_back({m_listenFd6, POLLIN, 0});

        for (const auto &client : sessions) {
            const int fd = ssh_get_fd(client->session);
            unsigned int events = static_cast<unsigned int>(POLLIN);
            if (hasBit(ssh_get_poll_flags(client->session), static_cast<unsigned int>(SSH_WRITE_PENDING))) {
                events |= static_cast<unsigned int>(POLLOUT);
            }
            fds.push_back({fd, static_cast<short>(events), 0});
            for (const auto &ch : client->channels) {
                unsigned int chEvents = 0U;
                if (ch->connecting) {
                    chEvents |= static_cast<unsigned int>(POLLOUT);
                } else {
                    if (!ch->targetEof && ch->toChannel.isEmpty()) {
                        chEvents |= static_cast<unsigned int>(POLLIN);
                    }
                    if (!ch->toTarget.isEmpty()) {
                        chEvents |= static_cast<unsigned int>(POLLOUT);
                    }
                }
                fds.push_back({chEvents != 0U ? ch->targetFd : -1, static_cast<short>(chEvents), 0});
            }
        }

        const int ready = poll(fds.data(), fds.size(), madeProgress ? 0 : 100);
        madeProgress = false;
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (m_stop) {
            break;
        }

        for (const int listenIdx : {1, 2}) {
            if (!hasBit(fds[listenIdx].revents, static_cast<unsigned int>(POLLIN))) {
                continue;
            }
            const int listenFd = fds[listenIdx].fd;
            while (true) {
                const int clientFd = accept(listenFd, nullptr, nullptr);
                if (clientFd == -1) {
                    break;
                }
                if (!setNonBlocking(clientFd)) {
                    close(clientFd);
                    continue;
                }

                auto client = std::make_unique<ClientSession>();
                client->bind = ssh_bind_new();
                client->session = ssh_new();
                if (!client->bind || !client->session) {
                    close(clientFd);
                    continue;
                }

                const int processConfig = 0;
                ssh_bind_options_set(client->bind, SSH_BIND_OPTIONS_PROCESS_CONFIG, &processConfig);

                ssh_key keyCopy = nullptr;
                {
                    QMutexLocker lock(&m_mutex);
                    keyCopy = ssh_key_dup(m_hostKey);
                }
                if (ssh_bind_options_set(client->bind, SSH_BIND_OPTIONS_IMPORT_KEY, keyCopy) != SSH_OK) {
                    ssh_key_free(keyCopy);
                    close(clientFd);
                    continue;
                }

                if (ssh_bind_accept_fd(client->bind, client->session, clientFd) != SSH_OK) {
                    close(clientFd);
                    continue;
                }

                ssh_set_blocking(client->session, 0);
                ssh_set_auth_methods(client->session, SSH_AUTH_METHOD_PASSWORD);

                client->recordForward = [mutex = &m_mutex, targets = &m_forwardedTargets](const QString &host, int port) {
                    if (!mutex || !targets) {
                        return;
                    }
                    QMutexLocker lock(mutex);
                    targets->append({host, port});
                };

                client->callbacks.userdata = client.get();
                client->callbacks.auth_password_function = onAuthPassword;
                ssh_callbacks_init(&client->callbacks);
                ssh_set_server_callbacks(client->session, &client->callbacks);
                ssh_set_message_callback(client->session, onMessage, client.get());

                sessions.push_back(std::move(client));
                m_acceptedSessions.fetch_add(1);
                m_activeSessions.fetch_add(1);
                madeProgress = true;
            }
        }

        for (auto sit = sessions.begin(); sit != sessions.end();) {
            auto &client = **sit;
            bool dropSession = false;

            if (!client.kexDone) {
                const int rc = ssh_handle_key_exchange(client.session);
                if (rc == SSH_OK) {
                    client.kexDone = true;
                    client.event = ssh_event_new();
                    if (!client.event || ssh_event_add_session(client.event, client.session) != SSH_OK) {
                        dropSession = true;
                    } else {
                        madeProgress = true;
                    }
                } else if (rc != SSH_AGAIN) {
                    dropSession = true;
                }
            } else {
                const int rc = ssh_event_dopoll(client.event, 0);
                const unsigned int closedMask = static_cast<unsigned int>(SSH_CLOSED) | static_cast<unsigned int>(SSH_CLOSED_ERROR);
                if (rc == SSH_ERROR || !ssh_is_connected(client.session) || hasBit(ssh_get_status(client.session), closedMask)) {
                    dropSession = true;
                }
            }

            if (!dropSession) {
                for (auto cit = client.channels.begin(); cit != client.channels.end();) {
                    auto &ch = **cit;
                    bool error = false;

                    if (ch.connecting) {
                        int soError = 0;
                        socklen_t len = sizeof(soError);
                        if (getsockopt(ch.targetFd, SOL_SOCKET, SO_ERROR, &soError, &len) == 0 && soError == 0) {
                            pollfd pfd{ch.targetFd, POLLOUT, 0};
                            if (poll(&pfd, 1, 0) > 0 && hasBit(pfd.revents, static_cast<unsigned int>(POLLOUT))) {
                                ch.connecting = false;
                                madeProgress = true;
                            }
                        } else {
                            error = true;
                        }
                    }

                    if (!error && !ch.connecting) {
                        if (!ch.toTarget.isEmpty()) {
                            const ssize_t written = send(ch.targetFd, ch.toTarget.constData(), static_cast<size_t>(ch.toTarget.size()), MSG_NOSIGNAL);
                            if (written > 0) {
                                ch.toTarget.remove(0, static_cast<qsizetype>(written));
                                madeProgress = true;
                            } else if (written == 0 || (errno != EAGAIN && errno != EINTR)) {
                                error = true;
                            }
                        }
                        if (!error && ch.channelEof && ch.toTarget.isEmpty() && !ch.targetShutdownWr) {
                            shutdown(ch.targetFd, SHUT_WR);
                            ch.targetShutdownWr = true;
                            madeProgress = true;
                        }
                        if (!error && !ch.targetEof && ch.toChannel.isEmpty()) {
                            char buffer[40960];
                            const ssize_t count = read(ch.targetFd, buffer, sizeof(buffer));
                            if (count > 0) {
                                ch.toChannel.append(buffer, static_cast<qsizetype>(count));
                                madeProgress = true;
                            } else if (count == 0) {
                                ch.targetEof = true;
                                madeProgress = true;
                            } else if (errno != EAGAIN && errno != EINTR) {
                                error = true;
                            }
                        }
                        if (!error && !ch.toChannel.isEmpty() && !ch.channelClosed) {
                            const int count = ssh_channel_write(ch.channel, ch.toChannel.constData(), static_cast<uint32_t>(ch.toChannel.size()));
                            if (count > 0) {
                                ch.toChannel.remove(0, count);
                                madeProgress = true;
                            } else if (count != 0 && count != SSH_AGAIN) {
                                error = true;
                            }
                        }
                        if (!error && ch.targetEof && ch.toChannel.isEmpty() && !ch.eofSentToChannel && !ch.channelClosed) {
                            const int rc = ssh_channel_send_eof(ch.channel);
                            if (rc == SSH_OK) {
                                ch.eofSentToChannel = true;
                                madeProgress = true;
                            } else if (rc != SSH_AGAIN) {
                                error = true;
                            }
                        }
                    }

                    if (error || (ch.channelClosed && ch.toTarget.isEmpty())
                        || (ch.eofSentToChannel && ch.channelEof && ch.toTarget.isEmpty() && ch.toChannel.isEmpty())) {
                        cit = client.channels.erase(cit);
                        madeProgress = true;
                    } else {
                        ++cit;
                    }
                }
            }

            if (dropSession) {
                sit = sessions.erase(sit);
                m_activeSessions.fetch_sub(1);
                madeProgress = true;
            } else {
                ++sit;
            }
        }
    }

    const int remaining = static_cast<int>(sessions.size());
    sessions.clear();
    m_activeSessions.fetch_sub(remaining);
}
