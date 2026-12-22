/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "fakesshserver.h"
#include "hostsettings.h"
#include "remoteview.h"
#include "settings.h"
#include "sshtunnelthread.h"

#include <KConfig>
#include <KConfigGroup>
#include <KPasswordDialog>

#include <QAbstractButton>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QMessageBox>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>

#include <sys/socket.h>

#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
#include <dlfcn.h>
#include <pwd.h>
#include <unistd.h>
#endif

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <memory>

#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
// libssh resolves ~/.ssh/known_hosts via getpwuid_r() before checking $HOME.
// Redirect pw_dir to the test's temporary HOME so tests never touch the user's known_hosts.
extern "C" Q_DECL_EXPORT int getpwuid_r(uid_t uid, struct passwd *pwd, char *buf, size_t buflen, struct passwd **result)
{
    using GetPwUidR = int (*)(uid_t, struct passwd *, char *, size_t, struct passwd **);
    static const auto realGetPwUidR = reinterpret_cast<GetPwUidR>(dlsym(RTLD_NEXT, "getpwuid_r"));
    if (!realGetPwUidR) {
        return ENOENT;
    }
    const int rc = realGetPwUidR(uid, pwd, buf, buflen, result);
    if (rc == 0 && *result && uid == getuid()) {
        if (const char *home = std::getenv("HOME"); home && *home) {
            pwd->pw_dir = const_cast<char *>(home);
        }
    }
    return rc;
}
#endif

// Only reached when something is broken, so long enough for a busy machine
static constexpr std::chrono::seconds Timeout{30};

struct PasswordReply {
    QString password;
    SshTunnelThread::PasswordOrigin origin;
};

Q_DECLARE_METATYPE(SshTunnelThread::PasswordRequestFlags)
Q_DECLARE_METATYPE(PasswordReply)

// A view of a remote desktop behind an SSH server, which stops where a plugin would connect.
class TunneledView : public RemoteView
{
    Q_OBJECT
public:
    explicit TunneledView(const FakeSshServer &server)
        : m_config(QString(), KConfig::SimpleConfig)
        , m_settings(m_config.group(QStringLiteral("host")))
    {
        m_host = QStringLiteral("127.0.0.1");
        m_port = RemotePort;
        m_settings.setUseSshTunnel(true);
        m_settings.setUseSshTunnelLoopback(true);
        m_settings.setSshTunnelPort(server.port());
        m_settings.setSshTunnelUserName(QStringLiteral("testuser"));
    }

    ~TunneledView() override
    {
        startQuitting();
    }

    HostSettings *hostSettings() override
    {
        return &m_settings;
    }

    static constexpr int RemotePort = 1;
    bool connecting = false;
    bool quitting = false;

protected:
    bool startConnection() override
    {
        connecting = true;
        return true;
    }
    void startQuittingConnection() override
    {
        quitting = true;
    }
    void handleKeyEvent(QKeyEvent *) override
    {
    }
    void handleWheelEvent(QWheelEvent *) override
    {
    }
    void handleMouseEvent(QMouseEvent *) override
    {
    }
    void handleLocalClipboardChanged(const QMimeData *) override
    {
    }

private:
    KConfig m_config; // In memory
    HostSettings m_settings;
};

class SshTunnelTest : public QObject
{
    Q_OBJECT

public:
    explicit SshTunnelTest(QString homePath)
        : m_homePath(std::move(homePath))
    {
    }

private Q_SLOTS:
    void initTestCase();
    void cleanup();

    void unknownHostKeyConfirmedAndRemembered();
    void hostKeyChangedDuringConfirmation();
    void hostKeyChangedAgainstKnownHosts();
    void passwordAuthentication_data();
    void passwordAuthentication();
    void concurrentForwardedChannels();
    void forwardTargetHost_data();
    void forwardTargetHost();
    void destroyWhileWaitingForPrompt();
    void viewConnectsThroughTunnel();
    void cancelViewPrompt_data();
    void cancelViewPrompt();

private:
    QString knownHostsPath() const;
    bool trustHostKey(const FakeSshServer &server, const QByteArray &host = QByteArrayLiteral("127.0.0.1"));

    QString m_homePath;
};

void SshTunnelTest::initTestCase()
{
    qRegisterMetaType<SshTunnelThread::PasswordRequestFlags>("PasswordRequestFlags");
    Settings::setWalletSupport(false); // Never use the keychain
}

void SshTunnelTest::cleanup()
{
    QDir(m_homePath + QStringLiteral("/.ssh")).removeRecursively();
}

QString SshTunnelTest::knownHostsPath() const
{
    return m_homePath + QStringLiteral("/.ssh/known_hosts");
}

bool SshTunnelTest::trustHostKey(const FakeSshServer &server, const QByteArray &host)
{
    if (!QDir().mkpath(m_homePath + QStringLiteral("/.ssh"))) {
        return false;
    }
    QFile file(knownHostsPath());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append)) {
        return false;
    }
    const QByteArray entry = server.knownHostsEntry(QString::fromUtf8(host));
    return file.write(entry) == entry.size();
}

// Regression of 955fee54: disconnect before prompting so an idle timeout cannot break the reconnect, then save the key.
void SshTunnelTest::unknownHostKeyConfirmedAndRemembered()
{
    FakeSshServer server;

    {
        SshTunnelThread tunnel(QByteArrayLiteral("127.0.0.1"), 1, 0, server.port(), QByteArrayLiteral("testuser"), true);
        QSignalSpy confirmSpy(&tunnel, &SshTunnelThread::hostKeyConfirmationRequested);
        QSignalSpy passwordSpy(&tunnel, &SshTunnelThread::passwordRequest);
        QSignalSpy errorSpy(&tunnel, &SshTunnelThread::errorMessage);

        tunnel.start();
        QVERIFY(QTest::qWaitFor(
            [&] {
                return !confirmSpy.isEmpty() || !errorSpy.isEmpty();
            },
            Timeout));
        QCOMPARE(errorSpy.size(), 0);
        QCOMPARE(confirmSpy.size(), 1);
        QCOMPARE(confirmSpy.first().at(0).toString(), QStringLiteral("127.0.0.1"));
        QCOMPARE(confirmSpy.first().at(1).toInt(), int(server.port()));
        QCOMPARE(confirmSpy.first().at(2).toString(), server.hostKeyFingerprint());

        // The first unauthenticated session must be closed while waiting for the user.
        QVERIFY(QTest::qWaitFor(
            [&] {
                return server.activeSessions() == 0;
            },
            Timeout));
        QCOMPARE(server.acceptedSessions(), 1);

        tunnel.acceptHostKey();

        // The host key is saved before authentication starts, so reaching passwordRequest proves it succeeded.
        QVERIFY(QTest::qWaitFor(
            [&] {
                return !passwordSpy.isEmpty() || !errorSpy.isEmpty();
            },
            Timeout));
        QCOMPARE(errorSpy.size(), 0);
        QCOMPARE(passwordSpy.size(), 1);
        QCOMPARE(server.acceptedSessions(), 2);
    }

    // A second tunnel to the same server must trust the saved host key without prompting again.
    SshTunnelThread secondTunnel(QByteArrayLiteral("127.0.0.1"), 1, 0, server.port(), QByteArrayLiteral("testuser"), true);
    QSignalSpy confirmSpy(&secondTunnel, &SshTunnelThread::hostKeyConfirmationRequested);
    QSignalSpy passwordSpy(&secondTunnel, &SshTunnelThread::passwordRequest);
    QSignalSpy errorSpy(&secondTunnel, &SshTunnelThread::errorMessage);

    secondTunnel.start();
    QVERIFY(QTest::qWaitFor(
        [&] {
            return !passwordSpy.isEmpty() || !errorSpy.isEmpty() || !confirmSpy.isEmpty();
        },
        Timeout));
    QCOMPARE(errorSpy.size(), 0);
    QCOMPARE(confirmSpy.size(), 0);
    QCOMPARE(passwordSpy.size(), 1);
}

void SshTunnelTest::hostKeyChangedDuringConfirmation()
{
    FakeSshServer server;
    SshTunnelThread tunnel(QByteArrayLiteral("127.0.0.1"), 1, 0, server.port(), QByteArrayLiteral("testuser"), true);
    QSignalSpy confirmSpy(&tunnel, &SshTunnelThread::hostKeyConfirmationRequested);
    QSignalSpy passwordSpy(&tunnel, &SshTunnelThread::passwordRequest);
    QSignalSpy readySpy(&tunnel, &SshTunnelThread::listenReady);
    QSignalSpy errorSpy(&tunnel, &SshTunnelThread::errorMessage);

    tunnel.start();
    QVERIFY(QTest::qWaitFor(
        [&] {
            return !confirmSpy.isEmpty() || !errorSpy.isEmpty();
        },
        Timeout));
    QCOMPARE(confirmSpy.size(), 1);
    QVERIFY(QTest::qWaitFor(
        [&] {
            return server.activeSessions() == 0;
        },
        Timeout));

    server.regenerateHostKey();
    tunnel.acceptHostKey();

    QVERIFY(QTest::qWaitFor(
        [&] {
            return !errorSpy.isEmpty() || !readySpy.isEmpty() || !passwordSpy.isEmpty();
        },
        Timeout));
    QCOMPARE(readySpy.size(), 0);
    QCOMPARE(passwordSpy.size(), 0);
    QCOMPARE(errorSpy.size(), 1);
    QCOMPARE(errorSpy.first().at(1).value<SshTunnelThread::Failure>(), SshTunnelThread::Failure::HostKey);
    QVERIFY(tunnel.wait(Timeout));
    QVERIFY(!QFile::exists(knownHostsPath()));
}

void SshTunnelTest::hostKeyChangedAgainstKnownHosts()
{
    FakeSshServer server;
    QVERIFY(trustHostKey(server));

    server.regenerateHostKey();

    SshTunnelThread tunnel(QByteArrayLiteral("127.0.0.1"), 1, 0, server.port(), QByteArrayLiteral("testuser"), true);
    QSignalSpy confirmSpy(&tunnel, &SshTunnelThread::hostKeyConfirmationRequested);
    QSignalSpy passwordSpy(&tunnel, &SshTunnelThread::passwordRequest);
    QSignalSpy readySpy(&tunnel, &SshTunnelThread::listenReady);
    QSignalSpy errorSpy(&tunnel, &SshTunnelThread::errorMessage);

    tunnel.start();
    QVERIFY(QTest::qWaitFor(
        [&] {
            return !errorSpy.isEmpty() || !readySpy.isEmpty() || !confirmSpy.isEmpty();
        },
        Timeout));
    QCOMPARE(confirmSpy.size(), 0);
    QCOMPARE(passwordSpy.size(), 0);
    QCOMPARE(readySpy.size(), 0);
    QCOMPARE(errorSpy.size(), 1);
    QCOMPARE(errorSpy.first().at(1).value<SshTunnelThread::Failure>(), SshTunnelThread::Failure::HostKey);
    QVERIFY(tunnel.wait(Timeout));
}

void SshTunnelTest::passwordAuthentication_data()
{
    QTest::addColumn<QList<PasswordReply>>("replies");
    QTest::addColumn<QList<SshTunnelThread::PasswordRequestFlags>>("expectedFlags");
    QTest::addColumn<bool>("expectSuccess");

    QTest::newRow("wallet password rejected, dialog succeeds")
        << QList<PasswordReply>{{QStringLiteral("wrong"), SshTunnelThread::PasswordFromWallet}, {QStringLiteral("secret"), SshTunnelThread::PasswordFromDialog}}
        << QList<SshTunnelThread::PasswordRequestFlags>{SshTunnelThread::NoFlags, SshTunnelThread::IgnoreWallet} << true;
    QTest::newRow("dialog password rejected without retry") << QList<PasswordReply>{{QStringLiteral("wrong"), SshTunnelThread::PasswordFromDialog}}
                                                            << QList<SshTunnelThread::PasswordRequestFlags>{SshTunnelThread::NoFlags} << false;
}

void SshTunnelTest::passwordAuthentication()
{
    QFETCH(QList<PasswordReply>, replies);
    QFETCH(QList<SshTunnelThread::PasswordRequestFlags>, expectedFlags);
    QFETCH(bool, expectSuccess);

    FakeSshServer server;
    QVERIFY(trustHostKey(server));

    SshTunnelThread tunnel(QByteArrayLiteral("127.0.0.1"), 1, 0, server.port(), QByteArrayLiteral("testuser"), true);
    QSignalSpy readySpy(&tunnel, &SshTunnelThread::listenReady);
    QSignalSpy errorSpy(&tunnel, &SshTunnelThread::errorMessage);
    QList<SshTunnelThread::PasswordRequestFlags> receivedFlags;

    connect(
        &tunnel,
        &SshTunnelThread::passwordRequest,
        this,
        [&](SshTunnelThread::PasswordRequestFlags flags) {
            const qsizetype index = receivedFlags.size();
            receivedFlags.append(flags);
            if (index < replies.size()) {
                tunnel.setPassword(replies[index].password, replies[index].origin);
            }
        },
        Qt::QueuedConnection);

    tunnel.start();
    QVERIFY(QTest::qWaitFor(
        [&] {
            return !readySpy.isEmpty() || !errorSpy.isEmpty();
        },
        Timeout));

    if (expectSuccess) {
        QCOMPARE(errorSpy.size(), 0);
        QCOMPARE(readySpy.size(), 1);
    } else {
        QVERIFY(tunnel.wait(Timeout));
        QCOMPARE(readySpy.size(), 0);
        QCOMPARE(errorSpy.size(), 1);
        QCOMPARE(errorSpy.first().at(1).value<SshTunnelThread::Failure>(), SshTunnelThread::Failure::Authentication);
    }
    QCOMPARE(receivedFlags, expectedFlags);
}

void SshTunnelTest::concurrentForwardedChannels()
{
    QTcpServer echoServer;
    QVERIFY(echoServer.listen(QHostAddress::LocalHost, 0));
    connect(&echoServer, &QTcpServer::newConnection, &echoServer, [&echoServer] {
        while (QTcpSocket *peer = echoServer.nextPendingConnection()) {
            connect(peer, &QTcpSocket::readyRead, peer, [peer] {
                peer->write(peer->readAll());
                // Flush before a back-to-back FIN closes QTcpSocket and drops buffered writes.
                peer->flush();
            });
            connect(peer, &QTcpSocket::readChannelFinished, peer, &QTcpSocket::disconnectFromHost);
            connect(peer, &QTcpSocket::disconnected, peer, &QObject::deleteLater);
        }
    });

    FakeSshServer server;
    QVERIFY(trustHostKey(server));

    SshTunnelThread tunnel(QByteArrayLiteral("127.0.0.1"), echoServer.serverPort(), 0, server.port(), QByteArrayLiteral("testuser"), true);
    connect(
        &tunnel,
        &SshTunnelThread::passwordRequest,
        this,
        [&tunnel] {
            tunnel.setPassword(QStringLiteral("secret"), SshTunnelThread::PasswordFromDialog);
        },
        Qt::QueuedConnection);
    int tunnelPort = 0;
    connect(
        &tunnel,
        &SshTunnelThread::listenReady,
        this,
        [&] {
            tunnelPort = tunnel.tunnelPort();
        },
        Qt::QueuedConnection);
    QSignalSpy errorSpy(&tunnel, &SshTunnelThread::errorMessage);

    tunnel.start();
    QVERIFY(QTest::qWaitFor(
        [&] {
            return tunnelPort > 0 || !errorSpy.isEmpty();
        },
        Timeout));
    QCOMPARE(errorSpy.size(), 0);
    QVERIFY(tunnelPort > 0);

    QTcpSocket sockA;
    QTcpSocket sockB;
    QByteArray receivedA;
    QByteArray receivedB;
    bool eofA = false;
    connect(&sockA, &QTcpSocket::readyRead, &sockA, [&] {
        receivedA.append(sockA.readAll());
    });
    connect(&sockA, &QTcpSocket::readChannelFinished, &sockA, [&] {
        receivedA.append(sockA.readAll());
        eofA = true;
    });
    connect(&sockB, &QTcpSocket::readyRead, &sockB, [&] {
        receivedB.append(sockB.readAll());
    });

    sockA.connectToHost(QHostAddress::LocalHost, tunnelPort);
    sockB.connectToHost(QHostAddress::LocalHost, tunnelPort);
    QVERIFY(QTest::qWaitFor(
        [&] {
            return sockA.state() == QAbstractSocket::ConnectedState && sockB.state() == QAbstractSocket::ConnectedState;
        },
        Timeout));

    // Larger than SshTunnelThread's 40960-byte read buffer to exercise partial non-blocking transfers.
    const QByteArray payloadA(65536, 'A');
    const QByteArray payloadB(65536, 'B');
    sockA.write(payloadA);
    sockB.write(payloadB);

    QVERIFY(QTest::qWaitFor(
        [&] {
            return receivedA.size() >= payloadA.size() && receivedB.size() >= payloadB.size();
        },
        Timeout));
    QCOMPARE(receivedA, payloadA);
    QCOMPARE(receivedB, payloadB);

    // Half-closing channel A immediately after writing must still deliver the echoed tail before remote EOF,
    // without disturbing channel B.
    const QByteArray tailA(16384, 'T');
    receivedA.clear();
    sockA.write(tailA);
    sockA.flush();
    QCOMPARE(sockA.bytesToWrite(), 0);
    QCOMPARE(::shutdown(int(sockA.socketDescriptor()), SHUT_WR), 0);
    QVERIFY(QTest::qWaitFor(
        [&] {
            return eofA;
        },
        Timeout));
    QCOMPARE(receivedA, tailA);

    const QByteArray tailB = QByteArrayLiteral("still-open");
    receivedB.clear();
    sockB.write(tailB);
    QVERIFY(QTest::qWaitFor(
        [&] {
            return receivedB.size() >= tailB.size();
        },
        Timeout));
    QCOMPARE(receivedB, tailB);
}

void SshTunnelTest::forwardTargetHost_data()
{
    QTest::addColumn<bool>("loopback");
    QTest::addColumn<QString>("expectedHost");

    QTest::newRow("loopback forwards to 127.0.0.1") << true << QStringLiteral("127.0.0.1");
    QTest::newRow("non-loopback forwards to target host") << false << QStringLiteral("localhost");
}

void SshTunnelTest::forwardTargetHost()
{
    QFETCH(bool, loopback);
    QFETCH(QString, expectedHost);

    QTcpServer echoServer;
    QVERIFY(echoServer.listen(QHostAddress::LocalHost, 0));

    FakeSshServer server;
    QVERIFY(trustHostKey(server, QByteArrayLiteral("localhost")));

    SshTunnelThread tunnel(QByteArrayLiteral("localhost"), echoServer.serverPort(), 0, server.port(), QByteArrayLiteral("testuser"), loopback);
    connect(
        &tunnel,
        &SshTunnelThread::passwordRequest,
        this,
        [&tunnel] {
            tunnel.setPassword(QStringLiteral("secret"), SshTunnelThread::PasswordFromDialog);
        },
        Qt::QueuedConnection);
    int tunnelPort = 0;
    connect(
        &tunnel,
        &SshTunnelThread::listenReady,
        this,
        [&] {
            tunnelPort = tunnel.tunnelPort();
        },
        Qt::QueuedConnection);
    QSignalSpy errorSpy(&tunnel, &SshTunnelThread::errorMessage);

    tunnel.start();
    QVERIFY(QTest::qWaitFor(
        [&] {
            return tunnelPort > 0 || !errorSpy.isEmpty();
        },
        Timeout));
    QCOMPARE(errorSpy.size(), 0);

    QTcpSocket client;
    client.connectToHost(QHostAddress::LocalHost, tunnelPort);
    QVERIFY(QTest::qWaitFor(
        [&] {
            return !server.forwardedTargets().isEmpty();
        },
        Timeout));
    QCOMPARE(server.forwardedTargets().constFirst(), (FakeSshServer::ForwardTarget{expectedHost, int(echoServer.serverPort())}));
}

void SshTunnelTest::destroyWhileWaitingForPrompt()
{
    FakeSshServer server;
    QVERIFY(trustHostKey(server));

    auto tunnel = std::make_unique<SshTunnelThread>(QByteArrayLiteral("127.0.0.1"), 1, 0, server.port(), QByteArrayLiteral("testuser"), true);
    QSignalSpy passwordSpy(tunnel.get(), &SshTunnelThread::passwordRequest);
    QSignalSpy readySpy(tunnel.get(), &SshTunnelThread::listenReady);
    QSignalSpy errorSpy(tunnel.get(), &SshTunnelThread::errorMessage);

    tunnel->start();
    QVERIFY(QTest::qWaitFor(
        [&] {
            return !passwordSpy.isEmpty() || !errorSpy.isEmpty();
        },
        Timeout));
    QCOMPARE(errorSpy.size(), 0);
    QCOMPARE(passwordSpy.size(), 1);

    // Destroying the tunnel while it waits for a reply must wake the thread and exit without errors.
    tunnel.reset();
    QCOMPARE(readySpy.size(), 0);
    QCOMPARE(errorSpy.size(), 0);
}

void SshTunnelTest::viewConnectsThroughTunnel()
{
    FakeSshServer server;
    TunneledView view(server);
    const QSignalSpy errors(&view, &RemoteView::connectionError);
    QVERIFY(view.start());

    QTRY_VERIFY_WITH_TIMEOUT(view.findChild<QMessageBox *>(), Timeout);
    const auto *hostKeyDialog = view.findChild<QMessageBox *>();
    const auto buttons = hostKeyDialog->buttons();
    for (QAbstractButton *button : buttons) {
        if (hostKeyDialog->buttonRole(button) == QMessageBox::AcceptRole) {
            button->click();
            break;
        }
    }

    QTRY_VERIFY_WITH_TIMEOUT(view.findChild<KPasswordDialog *>(), Timeout);
    QVERIFY(!view.connecting);
    auto *dialog = view.findChild<KPasswordDialog *>();
    dialog->setPassword(QStringLiteral("secret"));
    dialog->accept();

    QTRY_VERIFY_WITH_TIMEOUT(view.connecting, Timeout);
    QCOMPARE(errors.size(), 0);
    QTcpSocket socket;
    socket.connectToHost(view.host(), quint16(view.port()));
    QVERIFY(socket.waitForConnected(std::chrono::milliseconds(Timeout).count()));
    const QList<FakeSshServer::ForwardTarget> expected{{QStringLiteral("127.0.0.1"), TunneledView::RemotePort}};
    QTRY_COMPARE_WITH_TIMEOUT(server.forwardedTargets(), expected, Timeout);
}

void SshTunnelTest::cancelViewPrompt_data()
{
    QTest::addColumn<bool>("trusted");

    QTest::newRow("host key") << false;
    QTest::newRow("password") << true;
}

void SshTunnelTest::cancelViewPrompt()
{
    QFETCH(bool, trusted);

    FakeSshServer server;
    if (trusted) {
        QVERIFY(trustHostKey(server));
    }
    TunneledView view(server);
    const QSignalSpy errors(&view, &RemoteView::connectionError);
    QVERIFY(view.start());
    QTRY_VERIFY_WITH_TIMEOUT(view.findChild<QDialog *>(), Timeout);
    QCOMPARE(qobject_cast<KPasswordDialog *>(view.findChild<QDialog *>()) != nullptr, trusted);

    view.findChild<QDialog *>()->reject();

    QVERIFY(view.quitting);
    QVERIFY(view.canceledByUser()); // or the tab offers to connect again
    QVERIFY(!view.connecting);
    QCOMPARE(errors.size(), 0);
    QCOMPARE(QFile::exists(knownHostsPath()), trusted);
}

int main(int argc, char *argv[])
{
    // libssh reads ~/.ssh/known_hosts from HOME and contacts ssh-agent via SSH_AUTH_SOCK
    QTemporaryDir home;
    if (!home.isValid()) {
        qFatal("Cannot create temporary HOME directory");
    }
    for (const char *variable : {"HOME", "XDG_CONFIG_HOME", "XDG_CONFIG_DIRS", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR"}) {
        qputenv(variable, QFile::encodeName(home.path()));
    }
    qputenv("DBUS_SESSION_BUS_ADDRESS", "disabled:");
    qputenv("no_proxy", "*");
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qunsetenv("SSH_AUTH_SOCK");

    // Fail closed before any test runs if libssh would still resolve known_hosts outside the temporary HOME.
    ssh_session probe = ssh_new();
    if (!probe) {
        qFatal("Cannot create libssh probe session");
    }
    ssh_options_set(probe, SSH_OPTIONS_HOST, "127.0.0.1");
    ssh_options_parse_config(probe, nullptr);
    ssh_session_has_known_hosts_entry(probe);
    char *knownHosts = nullptr;
    const int rc = ssh_options_get(probe, SSH_OPTIONS_KNOWNHOSTS, &knownHosts);
    const QString resolvedKnownHosts = knownHosts ? QFile::decodeName(knownHosts) : QString();
    ssh_string_free_char(knownHosts);
    ssh_free(probe);
    if (rc != SSH_OK || !resolvedKnownHosts.startsWith(home.path() + QLatin1Char('/'))) {
        qFatal("libssh known_hosts path '%s' is not inside temporary HOME '%s'", qPrintable(resolvedKnownHosts), qPrintable(home.path()));
    }

    QApplication app(argc, argv);
    SshTunnelTest test(home.path());
    return QTest::qExec(&test, argc, argv);
}

#include "sshtunneltest.moc"
