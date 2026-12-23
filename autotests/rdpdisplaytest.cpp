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
#include <QWidget>

#include <chrono>
#include <memory>

// Stored value of RdpHostPreferences::Resolution::MatchWindow
static constexpr int MatchWindowResolution = 3;

// Only reached when something is broken, so long enough for a busy machine
static constexpr std::chrono::seconds Timeout{30};

class RdpDisplayTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void disconnectDuringResizeDelay();
    void resizeBeforeCapsIsDeferred();
    void cleanup();

private:
    void connectAndResize();

    RemoteViewFactory *m_factory = nullptr;
    KConfig m_config{QString(), KConfig::SimpleConfig};
    std::unique_ptr<QWidget> m_parent;
    std::unique_ptr<FakeRdpServer> m_server;
    std::unique_ptr<RemoteView> m_view;
};

void RdpDisplayTest::initTestCase()
{
    const auto result = KPluginFactory::instantiatePlugin<RemoteViewFactory>(KPluginMetaData(QStringLiteral(RDP_PLUGIN_FILE)), this);
    QVERIFY2(result, qPrintable(result.errorText));
    m_factory = result.plugin;
}

void RdpDisplayTest::cleanup()
{
    if (m_view) {
        m_view->connection()->startQuitting();
    }
    m_server.reset();
    QThreadPool::globalInstance()->waitForDone();
    m_view.reset();
    m_parent.reset();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

// Resizes before the DISP channel exists, then waits for the server to receive that size
void RdpDisplayTest::connectAndResize()
{
    m_parent = std::make_unique<QWidget>();
    m_parent->resize(800, 600);

    KConfigGroup group = m_config.group(QStringLiteral("host"));
    group.writeEntry("resolution", MatchWindowResolution);
    group.writeEntry("sound", 2); // Disabled
    group.writeEntry("securityNLA", false);

    m_server = std::make_unique<FakeRdpServer>();
    m_server->enableDisplay = true;

    const QUrl url(QStringLiteral("rdp://user:password@localhost:%1").arg(m_server->serverPort()));
    m_view.reset(m_factory->createView(m_factory->createConnection(url, group), m_parent.get()));
    const QSignalSpy disconnected(m_view->connection(), &RemoteConnection::disconnected);

    QVERIFY(m_view->connection()->start());
    m_view->scaleResize(1200, 800);

    const auto ready = [this, &disconnected] {
        return (m_view->connection()->status() == RemoteConnection::Connected && m_server->dispCreationStatus.has_value()) || !disconnected.isEmpty();
    };
    QVERIFY(QTest::qWaitFor(ready, Timeout));
    QVERIFY(disconnected.isEmpty());
    if (!m_server->dispCreationStatus) {
        QFAIL("DISP channel was not created");
    }
    QCOMPARE(*m_server->dispCreationStatus, 0);

    QVERIFY(m_server->sendDisplayControlCaps());
    QVERIFY(QTest::qWaitFor(
        [this] {
            return !m_server->monitorLayouts.isEmpty();
        },
        Timeout));
}

// The pending resize must end with the session. If it doesn't, AddressSanitizer reports it while the next test runs.
void RdpDisplayTest::disconnectDuringResizeDelay()
{
    connectAndResize();
    if (QTest::currentTestFailed()) {
        return;
    }
    m_view->scaleResize(1000, 700);
}

// Windows sends DisplayControlCaps only after logon; resizes made before the channel is ready must be held, not dropped.
void RdpDisplayTest::resizeBeforeCapsIsDeferred()
{
    connectAndResize();
    if (QTest::currentTestFailed()) {
        return;
    }

    QCOMPARE(m_server->monitorLayouts.size(), 1);
    const auto &monitors = m_server->monitorLayouts.first();
    QCOMPARE(monitors.size(), 1);
    QCOMPARE(monitors.first().flags, quint32(DISPLAY_CONTROL_MONITOR_PRIMARY));
    QCOMPARE(monitors.first().width, 1200u);
    QCOMPARE(monitors.first().height, 800u);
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
    RdpDisplayTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "rdpdisplaytest.moc"
