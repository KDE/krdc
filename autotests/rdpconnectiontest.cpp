/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "fakerdpserver.h"
#include "remoteviewfactory.h"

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

#include <chrono>
#include <memory>

// Only reached when something is broken, so long enough for a busy machine
static constexpr std::chrono::seconds Timeout{30};

class RdpConnectionTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void quitDuringLogin();
};

// FreeRDP reconnects after some errors, which logged in again without a tab
void RdpConnectionTest::quitDuringLogin()
{
    const auto factory = KPluginFactory::instantiatePlugin<RemoteViewFactory>(KPluginMetaData(QStringLiteral(RDP_PLUGIN_FILE)), this);
    QVERIFY2(factory, qPrintable(factory.errorText));
    KConfig config{QString(), KConfig::SimpleConfig}; // In memory
    KConfigGroup group = config.group(QStringLiteral("host"));
    group.writeEntry("resolution", 0); // Fixed size, whatever the screen
    group.writeEntry("sound", 2); // Disabled
    group.writeEntry("securityNLA", false);

    FakeRdpServer server;
    const QSignalSpy connections(&server, &QTcpServer::newConnection);
    const QUrl url(QStringLiteral("rdp://user:password@localhost:%1").arg(server.serverPort()));
    const std::unique_ptr<RemoteView> view(factory.plugin->createView(nullptr, url, group));
    server.onLogin = [&view] {
        view->startQuitting();
    };
    QVERIFY(view->start());
    QTRY_VERIFY_WITH_TIMEOUT(view->isQuitting(), Timeout);

    // RdpView stops the session in the global thread pool. After that, only a connection that waits to be accepted can be left.
    const auto finished = [&connections] {
        return connections.size() > 1 || QThreadPool::globalInstance()->waitForDone(0);
    };
    QVERIFY(QTest::qWaitFor(finished, Timeout));
    server.waitForNewConnection(0);
    QCOMPARE(connections.size(), 1);
}

int main(int argc, char *argv[])
{
    // FreeRDP finds the user's files without QStandardPaths, so test mode is not enough
    QTemporaryDir home;
    for (const char *variable : {"HOME", "XDG_CONFIG_HOME", "XDG_CONFIG_DIRS", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR"}) {
        qputenv(variable, QFile::encodeName(home.path()));
    }
    qputenv("DBUS_SESSION_BUS_ADDRESS", "disabled:");
    qputenv("no_proxy", "*");
    qputenv("QT_QPA_PLATFORM", "offscreen");

    QApplication app(argc, argv);
    RdpConnectionTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "rdpconnectiontest.moc"
