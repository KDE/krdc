/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "connectionerror.h"
#include "fakerdpgateway.h"
#include "fakerdpserver.h"
#include "remoteviewfactory.h"

#include <KConfig>
#include <KConfigGroup>
#include <KMessageDialog>
#include <KPluginFactory>
#include <KPluginMetaData>

#include <QApplication>
#include <QDialog>
#include <QFile>
#include <QPlainTextEdit>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>

#include <freerdp/error.h>
#include <winpr/crypto.h>

#include <chrono>
#include <memory>

// Only reached when something is broken, so long enough for a busy machine
static constexpr std::chrono::seconds Timeout{30};

// The server's certificate is for localhost only
static constexpr QLatin1String UntrustedHost("127.0.0.1");

class RdpConnectionTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void init();
    void cleanup();

    void quitDuringLogin();
    void refuseCertificate();
    void acceptCertificate_data();
    void acceptCertificate();
    void wrongPassword();
    void serverNotRunning();
    void gatewayTurnedOff();
    void invalidServerAddress_data();
    void invalidServerAddress();
    void acceptGatewayConsent();
    void declineGatewayConsent();
    void gatewayServiceMessage();
    void closedDuringSetup();
    void disconnectedByServer_data();
    void disconnectedByServer();

private:
    void createView(QLatin1String host = QLatin1String("localhost"));
    KMessageDialog *waitForCertificateDialog();
    bool waitForStopped();
    ConnectionError failToConnect();
    void createGateway();
    QPlainTextEdit *waitForGatewayText();

    RemoteViewFactory *m_factory = nullptr;
    KConfig m_config{QString(), KConfig::SimpleConfig}; // In memory
    std::unique_ptr<FakeRdpServer> m_server;
    std::unique_ptr<FakeRdpGateway> m_gateway;
    std::unique_ptr<RemoteView> m_view;
    bool m_loggedIn = false;
};

void RdpConnectionTest::initTestCase()
{
    const auto result = KPluginFactory::instantiatePlugin<RemoteViewFactory>(KPluginMetaData(QStringLiteral(RDP_PLUGIN_FILE)), this);
    QVERIFY2(result, qPrintable(result.errorText));
    m_factory = result.plugin;
}

void RdpConnectionTest::init()
{
    m_server = std::make_unique<FakeRdpServer>();
    m_loggedIn = false;

    m_config.deleteGroup(QStringLiteral("host"));
    KConfigGroup group = m_config.group(QStringLiteral("host"));
    group.writeEntry("resolution", 0); // Fixed size, whatever the screen
    group.writeEntry("sound", 2); // Disabled
    group.writeEntry("securityNLA", false);
    group.writeEntry("authPkgKerberos", false); // Would look for a domain controller
}

void RdpConnectionTest::cleanup()
{
    if (m_view) {
        m_view->connection()->startQuitting();
    }
    m_gateway.reset();
    m_server.reset();
    QThreadPool::globalInstance()->waitForDone();
    m_view.reset();
}

void RdpConnectionTest::createView(QLatin1String host)
{
    const QUrl url(QStringLiteral("rdp://user:password@%1:%2").arg(host).arg(m_server->serverPort()));
    m_view.reset(m_factory->createView(m_factory->createConnection(url, m_config.group(QStringLiteral("host"))), nullptr));
}

KMessageDialog *RdpConnectionTest::waitForCertificateDialog()
{
    const auto finished = [this] {
        return m_view->findChild<KMessageDialog *>() || m_view->connection()->status() == RemoteConnection::Connected;
    };
    return QTest::qWaitFor(finished, Timeout) ? m_view->findChild<KMessageDialog *>() : nullptr;
}

// RdpConnection stops the session in the global thread pool
bool RdpConnectionTest::waitForStopped()
{
    return QTest::qWaitFor(
        [] {
            return QThreadPool::globalInstance()->waitForDone(0);
        },
        Timeout);
}

// FreeRDP reconnects after some errors, which logged in again without a tab
void RdpConnectionTest::quitDuringLogin()
{
    const QSignalSpy connections(m_server.get(), &QTcpServer::newConnection);
    createView();
    m_server->onLogin = [this] {
        m_view->connection()->startQuitting();
    };
    QVERIFY(m_view->connection()->start());
    QTRY_VERIFY_WITH_TIMEOUT(m_view->connection()->isQuitting(), Timeout);

    // After the session has stopped, only a connection that waits to be accepted can be left.
    const auto finished = [&connections] {
        return connections.size() > 1 || QThreadPool::globalInstance()->waitForDone(0);
    };
    QVERIFY(QTest::qWaitFor(finished, Timeout));
    m_server->waitForNewConnection(0);
    QCOMPARE(connections.size(), 1);
}

void RdpConnectionTest::refuseCertificate()
{
    m_server->onLogin = [this] {
        m_loggedIn = true;
    };
    createView(UntrustedHost);
    QVERIFY(m_view->connection()->start());
    KMessageDialog *dialog = waitForCertificateDialog();
    QVERIFY(dialog);

    dialog->reject();

    QVERIFY(waitForStopped());
    QVERIFY(!m_loggedIn);
    QVERIFY(m_view->connection()->isQuitting());
    QVERIFY(m_view->connection()->canceledByUser()); // or the tab offers to connect again
}

void RdpConnectionTest::acceptCertificate_data()
{
    QTest::addColumn<bool>("remember");

    QTest::newRow("once") << false;
    QTest::newRow("remember") << true;
}

void RdpConnectionTest::acceptCertificate()
{
    QFETCH(bool, remember);

    createView(UntrustedHost);
    QVERIFY(m_view->connection()->start());
    KMessageDialog *dialog = waitForCertificateDialog();
    QVERIFY(dialog);
    dialog->setDontAskAgainChecked(remember);
    dialog->done(KMessageDialog::PrimaryAction);
    QTRY_COMPARE_WITH_TIMEOUT(m_view->connection()->status(), RemoteConnection::Connected, Timeout);
    m_view->connection()->startQuitting();
    QVERIFY(waitForStopped());

    createView(UntrustedHost);
    QVERIFY(m_view->connection()->start());
    QCOMPARE(waitForCertificateDialog() == nullptr, remember);
}

// Returns the error, which has an unknown stage if there was none
ConnectionError RdpConnectionTest::failToConnect()
{
    const QSignalSpy errors(m_view->connection(), &RemoteConnection::connectionError);
    const auto failed = [&errors] {
        return !errors.isEmpty();
    };
    if (!m_view->connection()->start() || !QTest::qWaitFor(failed, Timeout)) {
        return {};
    }
    return errors.first().first().value<ConnectionError>();
}

// Repeating a wrong password by reconnecting automatically could lock the account
void RdpConnectionTest::wrongPassword()
{
    BYTE hash[WINPR_MD4_DIGEST_LENGTH];
    if (!winpr_Digest(WINPR_MD_MD4, "", 0, hash, sizeof(hash))) {
        QSKIP("Network Level Authentication needs MD4, which this OpenSSL does not have");
    }

    m_server->rejectLogins = true;
    m_config.group(QStringLiteral("host")).writeEntry("securityNLA", true);
    createView();

    const ConnectionError error = failToConnect();

    QCOMPARE(error.stage, ConnectionError::Stage::Authentication);
    QVERIFY(!error.transient);
}

void RdpConnectionTest::serverNotRunning()
{
    createView();
    m_server->close();

    const ConnectionError error = failToConnect();

    QCOMPARE(error.stage, ConnectionError::Stage::Network);
    QVERIFY(error.transient);
}

// Its address stays saved, but advice about it only misleads
void RdpConnectionTest::gatewayTurnedOff()
{
    const QString gateway = QStringLiteral("gateway.invalid");
    KConfigGroup group = m_config.group(QStringLiteral("host"));
    group.writeEntry("useGateway", false);
    group.writeEntry("gatewayServer", gateway);
    createView();
    m_server->close();

    const ConnectionError error = failToConnect();

    QCOMPARE(error.stage, ConnectionError::Stage::Network);
    QVERIFY(!error.steps.join(QLatin1Char('\n')).contains(gateway));
}

void RdpConnectionTest::invalidServerAddress_data()
{
    QTest::addColumn<QString>("option");
    QTest::addColumn<QString>("addressKey");

    QTest::newRow("gateway") << QStringLiteral("useGateway") << QStringLiteral("gatewayServer");
    QTest::newRow("proxy") << QStringLiteral("useProxy") << QStringLiteral("proxyHost");
}

// Connecting directly instead would send the login around the gateway or proxy
void RdpConnectionTest::invalidServerAddress()
{
    QFETCH(const QString, option);
    QFETCH(const QString, addressKey);
    const QString address = QStringLiteral("server:99999");
    KConfigGroup group = m_config.group(QStringLiteral("host"));
    group.writeEntry(option, true);
    group.writeEntry(addressKey, address);
    const QSignalSpy connections(m_server.get(), &QTcpServer::newConnection);
    createView();

    const ConnectionError error = failToConnect();

    QVERIFY(error.message.contains(address));
    QVERIFY(connections.isEmpty());
}

void RdpConnectionTest::createGateway()
{
    m_gateway = std::make_unique<FakeRdpGateway>();
    KConfigGroup group = m_config.group(QStringLiteral("host"));
    group.writeEntry("useGateway", true);
    group.writeEntry("gatewayServer", QStringLiteral("localhost:%1").arg(m_gateway->serverPort()));
}

QPlainTextEdit *RdpConnectionTest::waitForGatewayText()
{
    const auto shown = [this] {
        return m_view->findChild<QPlainTextEdit *>() != nullptr;
    };
    return QTest::qWaitFor(shown, Timeout) ? m_view->findChild<QPlainTextEdit *>() : nullptr;
}

void RdpConnectionTest::acceptGatewayConsent()
{
    createGateway();
    m_gateway->consentMessage = QStringLiteral("Only for <b>staff</b> & guests");
    createView();
    QVERIFY(m_view->connection()->start());
    const QPlainTextEdit *text = waitForGatewayText();
    QVERIFY(text);
    QCOMPARE(text->toPlainText(), m_gateway->consentMessage);
    QVERIFY(!m_gateway->consented);

    qobject_cast<QDialog *>(text->window())->accept();

    QTRY_VERIFY_WITH_TIMEOUT(m_gateway->consented, Timeout);
}

void RdpConnectionTest::declineGatewayConsent()
{
    createGateway();
    m_gateway->consentMessage = QStringLiteral("Only for staff");
    createView();
    const QSignalSpy errors(m_view->connection(), &RemoteConnection::connectionError);
    QVERIFY(m_view->connection()->start());
    const QPlainTextEdit *text = waitForGatewayText();
    QVERIFY(text);

    qobject_cast<QDialog *>(text->window())->reject();

    QVERIFY(waitForStopped());
    QVERIFY(!m_gateway->consented);
    QVERIFY(m_view->connection()->canceledByUser());
    QVERIFY(errors.isEmpty());
}

// Refusing the message, or waiting for the user to read it, would stop the connection
void RdpConnectionTest::gatewayServiceMessage()
{
    createGateway();
    createView();
    QVERIFY(m_view->connection()->start());

    const auto finished = [this] {
        return m_gateway->answeredAfterMessage || m_view->connection()->status() == RemoteConnection::Disconnected;
    };
    QVERIFY(QTest::qWaitFor(finished, Timeout));
    QVERIFY(m_gateway->answeredAfterMessage);
}

void RdpConnectionTest::closedDuringSetup()
{
    connect(m_server.get(), &QTcpServer::newConnection, this, [this] {
        m_server->disconnectClient();
    });
    createView();

    const ConnectionError error = failToConnect();

    QCOMPARE(error.stage, ConnectionError::Stage::Session);
    QVERIFY(error.transient);
}

void RdpConnectionTest::disconnectedByServer_data()
{
    QTest::addColumn<quint32>("errorInfo");
    QTest::addColumn<bool>("isError");
    QTest::addColumn<ConnectionError::Stage>("stage");
    QTest::addColumn<bool>("reconnects");

    // Reconnecting would take the session back from the other user
    QTest::newRow("taken over by another user") << quint32(ERRINFO_DISCONNECTED_BY_OTHER_CONNECTION) << true << ConnectionError::Stage::SessionEnded << false;
    QTest::newRow("user signed out") << quint32(ERRINFO_LOGOFF_BY_USER) << false << ConnectionError::Stage::Unknown << false;
    QTest::newRow("connection lost") << quint32(ERRINFO_SUCCESS) << true << ConnectionError::Stage::ConnectionLost << true;
}

void RdpConnectionTest::disconnectedByServer()
{
    QFETCH(quint32, errorInfo);
    QFETCH(bool, isError);
    QFETCH(ConnectionError::Stage, stage);
    QFETCH(bool, reconnects);

    createView();
    QSignalSpy errors(m_view->connection(), &RemoteConnection::connectionError);
    const QSignalSpy disconnected(m_view->connection(), &RemoteConnection::disconnected);
    QVERIFY(m_view->connection()->start());
    QTRY_COMPARE_WITH_TIMEOUT(m_view->connection()->status(), RemoteConnection::Connected, Timeout);

    m_server->disconnectClient(errorInfo);

    QTRY_COMPARE_WITH_TIMEOUT(disconnected.size(), 1, Timeout);
    QCOMPARE(errors.size(), isError ? 1 : 0);
    QCOMPARE(m_view->connection()->canceledByUser(), !isError);
    if (isError) {
        const auto error = errors.first().first().value<ConnectionError>();
        QCOMPARE(error.stage, stage);
        QCOMPARE(error.transient, reconnects);
    }
}

int main(int argc, char *argv[])
{
    // FreeRDP finds the user's files without QStandardPaths, so test mode is not enough
    QTemporaryDir home;
    for (const char *variable : {"HOME", "XDG_CONFIG_HOME", "XDG_CONFIG_DIRS", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR"}) {
        qputenv(variable, QFile::encodeName(home.path()));
    }
    qputenv("DBUS_SESSION_BUS_ADDRESS", "disabled:");
    qputenv("KRB5_CONFIG", "/dev/null"); // The gateway login would look for the default realm's server
    qputenv("no_proxy", "*");
    qputenv("QT_QPA_PLATFORM", "offscreen");

    QApplication app(argc, argv);
    RdpConnectionTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "rdpconnectiontest.moc"
