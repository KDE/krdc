/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

// First, because libvncserver defines SOCKET as a macro
#ifdef HAVE_RDP
#include "fakerdpgateway.h"
#include "fakerdpserver.h"
#include <winpr/crypto.h>
#endif

#include "connectionerror.h"
#include "fakekwallet.h"
#include "fakevncserver.h"
#include "remoteviewfactory.h"
#include "settings.h"

#ifdef HAVE_SPICE
#include "fakespiceserver.h"
#endif

#include <KConfig>
#include <KConfigGroup>
#include <KPluginFactory>
#include <KPluginMetaData>

#include <QApplication>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>

#include <qt6keychain/keychain.h>

#include <chrono>
#include <memory>
#include <vector>

#include <unistd.h>

// Only reached when something is broken, so long enough for a busy machine
static constexpr std::chrono::seconds Timeout{30};

using Passwords = QMap<QString, QString>;
using Answer = FakeVncServer::LoginAnswer;

class SavedPasswordTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init();
    void cleanup();

    void savedPassword_data();
    void savedPassword();
    void rejectedPassword_data();
    void rejectedPassword();
    void rightVncPasswordKept_data();
    void rightVncPasswordKept();
    void wrongVncPasswordDeleted();
    void notSaved_data();
    void notSaved();
#ifdef HAVE_RDP
    void rejectedRdpPassword();
    void refusedGatewayLogin();
#endif

private:
    QUrl startServer(const QString &protocol);
    void createConnection(const QUrl &url);
    void closeConnection();
    void provideLogin(const QString &password, bool save);
    bool finishWalletJobs();

    std::unique_ptr<KConfig> m_config;
    std::unique_ptr<FakeKWallet> m_wallet;
    std::unique_ptr<FakeVncServer> m_vncServer;
#ifdef HAVE_RDP
    std::unique_ptr<FakeRdpServer> m_rdpServer;
    std::unique_ptr<FakeRdpGateway> m_gateway;
#endif
#ifdef HAVE_SPICE
    std::unique_ptr<FakeSpiceServer> m_spiceServer;
#endif
    std::unique_ptr<RemoteConnection> m_connection;
};

void SavedPasswordTest::init()
{
    Settings::setWalletSupport(true);
    m_wallet = std::make_unique<FakeKWallet>();

    m_config = std::make_unique<KConfig>(QString(), KConfig::SimpleConfig); // In memory
    KConfigGroup group = m_config->group(QStringLiteral("host"));
    // RDP
    group.writeEntry("resolution", 0); // Fixed size, whatever the screen
    group.writeEntry("sound", 2); // Disabled
    group.writeEntry("securityNLA", false);
    group.writeEntry("authPkgKerberos", false); // Would look for a domain controller
    // SPICE
    group.writeEntry("enableAudio", false);
    group.writeEntry("enableMicrophone", false);
}

void SavedPasswordTest::cleanup()
{
    closeConnection();
    const bool vncClientLeft = !m_vncServer
        || QTest::qWaitFor(
            [this] {
                return !m_vncServer->hasClient();
            },
            Timeout);
    const bool walletFinished = finishWalletJobs();

    // Release everything before checking, or the next test can't start
    m_vncServer.reset();
#ifdef HAVE_RDP
    m_gateway.reset();
    m_rdpServer.reset();
#endif
#ifdef HAVE_SPICE
    m_spiceServer.reset();
#endif
    m_wallet.reset();

    QVERIFY(vncClientLeft);
    QVERIFY(walletFinished);
}

// The VNC and SPICE servers only accept the password "secret"
QUrl SavedPasswordTest::startServer(const QString &protocol)
{
#ifdef HAVE_RDP
    if (protocol == QLatin1String("rdp")) {
        m_rdpServer = std::make_unique<FakeRdpServer>();
        return QUrl(QStringLiteral("rdp://user@localhost:%1").arg(m_rdpServer->serverPort()));
    }
#endif
#ifdef HAVE_SPICE
    if (protocol == QLatin1String("spice")) {
        m_spiceServer = std::make_unique<FakeSpiceServer>();
        m_spiceServer->requirePassword("secret");
        return QUrl(QStringLiteral("spice://127.0.0.1:%1").arg(m_spiceServer->serverPort()));
    }
#endif
    m_vncServer = std::make_unique<FakeVncServer>(FakeVncServer::Options{.password = QByteArrayLiteral("secret")});
    return QUrl(QStringLiteral("vnc://127.0.0.1:%1").arg(m_vncServer->serverPort()));
}

void SavedPasswordTest::createConnection(const QUrl &url)
{
    static const QMap<QString, QString> plugins{
        {QStringLiteral("vnc"), QStringLiteral(VNC_PLUGIN_FILE)},
#ifdef HAVE_RDP
        {QStringLiteral("rdp"), QStringLiteral(RDP_PLUGIN_FILE)},
#endif
#ifdef HAVE_SPICE
        {QStringLiteral("spice"), QStringLiteral(SPICE_PLUGIN_FILE)},
#endif
    };
    const auto result = KPluginFactory::instantiatePlugin<RemoteViewFactory>(KPluginMetaData(plugins.value(url.scheme())), this);
    if (!result) {
        qFatal("%s", qPrintable(result.errorText));
    }
    m_connection.reset(result.plugin->createConnection(url, m_config->group(QStringLiteral("host"))));
}

void SavedPasswordTest::closeConnection()
{
    if (m_connection) {
        m_connection->startQuitting();
        QThreadPool::globalInstance()->waitForDone(); // RdpConnection stops the session there
        m_connection.reset();
    }
}

void SavedPasswordTest::provideLogin(const QString &password, bool save)
{
    m_connection->provideLogin({.user = QStringLiteral("user"), .domain = {}, .password = password}, save);
}

// The wallet handles requests in order, so those sent before are done once it has handled this one
bool SavedPasswordTest::finishWalletJobs()
{
    auto *job = new QKeychain::WritePasswordJob(QStringLiteral("KRDC"), this);
    job->setKey(QStringLiteral("last"));
    job->setTextData(QStringLiteral("last"));
    const QSignalSpy finished(job, &QKeychain::Job::finished);
    job->start();
    return QTest::qWaitFor(
               [&finished] {
                   return !finished.isEmpty();
               },
               Timeout)
        && m_wallet->passwords.remove(QStringLiteral("last")) == 1;
}

void SavedPasswordTest::savedPassword_data()
{
    QTest::addColumn<QString>("protocol");

    QTest::newRow("VNC") << QStringLiteral("vnc");
#ifdef HAVE_SPICE
    QTest::newRow("SPICE") << QStringLiteral("spice");
#endif
}

// Looking under another key would lose the passwords of all users
void SavedPasswordTest::savedPassword()
{
    QFETCH(QString, protocol);

    const QUrl url = startServer(protocol);
    m_wallet->passwords = {{url.toString(), QStringLiteral("secret")}};
    createConnection(url);
    const QSignalSpy requests(m_connection.get(), &RemoteConnection::loginRequested);

    QVERIFY(m_connection->start());
    QTRY_VERIFY_WITH_TIMEOUT(m_connection->status() == RemoteConnection::Connected || !requests.isEmpty(), Timeout);
    QCOMPARE(requests.size(), 0);
}

void SavedPasswordTest::rejectedPassword_data()
{
    savedPassword_data();
}

void SavedPasswordTest::rejectedPassword()
{
    QFETCH(QString, protocol);

    const QUrl url = startServer(protocol);
    m_wallet->passwords = {{url.toString(), QStringLiteral("old")}};
    createConnection(url);
    const QSignalSpy requests(m_connection.get(), &RemoteConnection::loginRequested);

    QVERIFY(m_connection->start());
    QTRY_COMPARE_WITH_TIMEOUT(requests.size(), 1, Timeout);
    if (protocol != QLatin1String("vnc")) { // See wrongVncPasswordDeleted()
        QTRY_COMPARE_WITH_TIMEOUT(m_wallet->passwords, Passwords(), Timeout);
    }
    provideLogin(QStringLiteral("typo"), true);
    QTRY_COMPARE_WITH_TIMEOUT(requests.size(), 2, Timeout);
    provideLogin(QStringLiteral("secret"), true);

    QTRY_COMPARE_WITH_TIMEOUT(m_wallet->passwords, (Passwords{{url.toString(), QStringLiteral("secret")}}), Timeout);
    QCOMPARE(m_wallet->savedPasswords, QStringList{QStringLiteral("secret")}); // Not the typo
}

void SavedPasswordTest::rightVncPasswordKept_data()
{
    QTest::addColumn<bool>("resetBeforeLogin");
    QTest::addColumn<Answer>("answer");
    QTest::addColumn<bool>("asksAgain");

    QTest::newRow("connection lost before the password was sent") << true << Answer::CheckPassword << true;
    QTest::newRow("connection lost after the password was sent") << false << Answer::Disconnect << true;
    QTest::newRow("user at the server declined") << false << Answer::Reject << true;
    QTest::newRow("server blocks logins") << false << Answer::TooManyTries << false; // Trying again would extend the block
}

void SavedPasswordTest::rightVncPasswordKept()
{
    QFETCH(bool, resetBeforeLogin);
    QFETCH(Answer, answer);
    QFETCH(bool, asksAgain);

    const QUrl url = startServer(QStringLiteral("vnc"));
    m_vncServer->loginAnswer = answer;
    if (resetBeforeLogin) {
        m_wallet->onRead = [this] {
            m_vncServer->resetConnection();
        };
    }
    const Passwords saved{{url.toString(), QStringLiteral("secret")}};
    m_wallet->passwords = saved;
    createConnection(url);
    const QSignalSpy requests(m_connection.get(), &RemoteConnection::loginRequested);
    const QSignalSpy errors(m_connection.get(), &RemoteConnection::connectionError);

    QVERIFY(m_connection->start());
    QTRY_COMPARE_WITH_TIMEOUT(requests.size() + errors.size(), 1, Timeout);
    QCOMPARE(requests.size(), asksAgain ? 1 : 0);
    if (asksAgain) {
        m_wallet->onRead = {};
        m_vncServer->loginAnswer = Answer::CheckPassword;
        provideLogin(QStringLiteral("secret"), false);
        QTRY_COMPARE_WITH_TIMEOUT(m_connection->status(), RemoteConnection::Connected, Timeout);
    }
    QVERIFY(finishWalletJobs());
    QCOMPARE(m_wallet->passwords, saved);
}

// Otherwise it would be tried first on every connection, until the server blocks logins
void SavedPasswordTest::wrongVncPasswordDeleted()
{
    const QUrl url = startServer(QStringLiteral("vnc"));
    const Passwords saved{{url.toString(), QStringLiteral("old")}};
    m_wallet->passwords = saved;
    createConnection(url);
    const QSignalSpy requests(m_connection.get(), &RemoteConnection::loginRequested);

    QVERIFY(m_connection->start());
    QTRY_COMPARE_WITH_TIMEOUT(requests.size(), 1, Timeout);
    QVERIFY(finishWalletJobs());
    QCOMPARE(m_wallet->passwords, saved); // The user may still cancel

    provideLogin(QStringLiteral("secret"), false);
    QTRY_COMPARE_WITH_TIMEOUT(m_wallet->passwords, Passwords(), Timeout);
}

void SavedPasswordTest::notSaved_data()
{
    QTest::addColumn<bool>("walletSupport");
    QTest::addColumn<bool>("save");

    QTest::newRow("user declines") << true << false;
    QTest::newRow("saving turned off") << false << true;
}

void SavedPasswordTest::notSaved()
{
    QFETCH(bool, walletSupport);
    QFETCH(bool, save);

    Settings::setWalletSupport(walletSupport);
    createConnection(startServer(QStringLiteral("vnc")));
    const QSignalSpy requests(m_connection.get(), &RemoteConnection::loginRequested);

    QVERIFY(m_connection->start());
    QTRY_COMPARE_WITH_TIMEOUT(requests.size(), 1, Timeout);
    provideLogin(QStringLiteral("secret"), save);
    QTRY_COMPARE_WITH_TIMEOUT(m_connection->status(), RemoteConnection::Connected, Timeout);

    QVERIFY(finishWalletJobs());
    QCOMPARE(m_wallet->passwords, Passwords());
}

#ifdef HAVE_RDP
// Trying it again on the next connection could lock the account
void SavedPasswordTest::rejectedRdpPassword()
{
    BYTE hash[WINPR_MD4_DIGEST_LENGTH];
    if (!winpr_Digest(WINPR_MD_MD4, "", 0, hash, sizeof(hash))) {
        QSKIP("Network Level Authentication needs MD4, which this OpenSSL does not have");
    }

    const QUrl url = startServer(QStringLiteral("rdp"));
    m_rdpServer->rejectLogins = true;
    m_config->group(QStringLiteral("host")).writeEntry("securityNLA", true);
    m_wallet->passwords = {{url.toString(), QStringLiteral("old")}};
    createConnection(url);
    const QSignalSpy requests(m_connection.get(), &RemoteConnection::loginRequested);
    const QSignalSpy errors(m_connection.get(), &RemoteConnection::connectionError);

    QVERIFY(m_connection->start());
    QTRY_COMPARE_WITH_TIMEOUT(requests.size(), 1, Timeout);
    QVERIFY(finishWalletJobs());
    QCOMPARE(m_wallet->passwords, Passwords());

    provideLogin(QStringLiteral("typo"), true);
    QTRY_COMPARE_WITH_TIMEOUT(errors.size(), 1, Timeout);
    QVERIFY(finishWalletJobs());
    QCOMPARE(m_wallet->passwords, Passwords());
}

// Trying it again on the next connection could lock the account
void SavedPasswordTest::refusedGatewayLogin()
{
    const QUrl url = startServer(QStringLiteral("rdp"));
    m_gateway = std::make_unique<FakeRdpGateway>();
    m_gateway->refuseLogins = true;
    const QString gateway = QStringLiteral("localhost:%1").arg(m_gateway->serverPort());
    KConfigGroup group = m_config->group(QStringLiteral("host"));
    group.writeEntry("useGateway", true);
    group.writeEntry("gatewayServer", gateway);
    group.writeEntry("gatewayUsername", QStringLiteral("gatewayuser"));
    m_wallet->passwords = {
        {url.toString(), QStringLiteral("secret")},
        {QStringLiteral("GATEWAY%1/%2").arg(url.toString(), gateway), QStringLiteral("old")},
    };

    for (const qsizetype expectedRequests : {0, 1}) {
        createConnection(url);
        const QSignalSpy requests(m_connection.get(), &RemoteConnection::loginRequested);
        const QSignalSpy errors(m_connection.get(), &RemoteConnection::connectionError);
        QVERIFY(m_connection->start());
        QTRY_COMPARE_WITH_TIMEOUT(requests.size() + errors.size(), 1, Timeout);
        QCOMPARE(requests.size(), expectedRequests);
        closeConnection();
    }
}
#endif

int main(int argc, char *argv[])
{
    // Start again on a session bus of its own, away from the user's wallet
    static constexpr char OnPrivateBus[] = "KRDC_TEST_ON_PRIVATE_BUS";
    if (!qEnvironmentVariableIsSet(OnPrivateBus)) {
        qputenv(OnPrivateBus, "1");
        std::vector<const char *> arguments{DBUS_RUN_SESSION, "--config-file=" PRIVATE_BUS_CONFIG, "--"};
        arguments.insert(arguments.end(), argv, argv + argc);
        arguments.push_back(nullptr);
        execv(DBUS_RUN_SESSION, const_cast<char **>(arguments.data()));
        qFatal("Cannot run " DBUS_RUN_SESSION);
    }

    QTemporaryDir home;
    for (const char *variable : {"HOME", "XDG_CONFIG_HOME", "XDG_CONFIG_DIRS", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR"}) {
        qputenv(variable, QFile::encodeName(home.path()));
    }
    qputenv("QTKEYCHAIN_BACKEND", "kwallet6");
    qputenv("KRB5_CONFIG", "/dev/null"); // The gateway login would look for the default realm's server
    qputenv("no_proxy", "*");
    qputenv("QT_QPA_PLATFORM", "offscreen");

    QApplication app(argc, argv);
    SavedPasswordTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "savedpasswordtest.moc"
