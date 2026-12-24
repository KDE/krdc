/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "fakespiceserver.h"
#include "remoteviewfactory.h"

#include <KConfig>
#include <KConfigGroup>
#include <KPluginFactory>
#include <KPluginMetaData>

#include <QApplication>
#include <QFile>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QTemporaryDir>
#include <QTest>

#include <chrono>
#include <memory>

// Only reached when something is broken, so long enough for a busy machine
static constexpr std::chrono::seconds Timeout{30};

class SpiceConnectionTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void init();
    void cleanup();

    void relativeMouseFromCorner();

private:
    void pressKey(quint32 keycode);
    void moveMouse(const QPointF &position);

    KConfig m_config{QString(), KConfig::SimpleConfig}; // In memory
    RemoteViewFactory *m_factory = nullptr;
    std::unique_ptr<FakeSpiceServer> m_server;
    std::unique_ptr<RemoteConnection> m_connection;
};

void SpiceConnectionTest::initTestCase()
{
    const auto result = KPluginFactory::instantiatePlugin<RemoteViewFactory>(KPluginMetaData(QStringLiteral(SPICE_PLUGIN_FILE)), this);
    QVERIFY2(result, qPrintable(result.errorText));
    m_factory = result.plugin;
}

void SpiceConnectionTest::init()
{
    KConfigGroup group = m_config.group(QStringLiteral("host"));
    group.writeEntry("enableAudio", false);
    group.writeEntry("enableMicrophone", false);

    m_server = std::make_unique<FakeSpiceServer>();
    m_connection.reset(m_factory->createConnection(QUrl(QStringLiteral("spice://127.0.0.1:%1").arg(m_server->serverPort())), group));
    QVERIFY(m_connection->start());

    // The input channel opens some time after connecting, and drops input until then
    const auto receivesInput = [this] {
        pressKey(96); // F12
        return !m_server->scanCodes.isEmpty();
    };
    QVERIFY(QTest::qWaitFor(receivesInput, Timeout));
}

void SpiceConnectionTest::cleanup()
{
    m_connection->startQuitting();
    m_connection.reset();
    m_server.reset();
}

void SpiceConnectionTest::pressKey(quint32 keycode)
{
    QKeyEvent press(QEvent::KeyPress, Qt::Key_unknown, Qt::NoModifier, keycode, 0, 0);
    QKeyEvent release(QEvent::KeyRelease, Qt::Key_unknown, Qt::NoModifier, keycode, 0, 0);
    m_connection->sendKeyEvent(&press);
    m_connection->sendKeyEvent(&release);
}

void SpiceConnectionTest::moveMouse(const QPointF &position)
{
    QMouseEvent event(QEvent::MouseMove, position, position, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    m_connection->sendMouseEvent(&event);
}

// The top left corner was mistaken for not knowing the last position, which lost the movement away from it
void SpiceConnectionTest::relativeMouseFromCorner()
{
    moveMouse({40, 30});
    moveMouse({0, 0});
    moveMouse({10, 5});

    // Input arrives in order, so the server has all movement once it has this key
    pressKey(38); // A
    const auto received = [this] {
        return m_server->scanCodes.contains(0x1e);
    };
    QVERIFY(QTest::qWaitFor(received, Timeout));
    QCOMPARE(m_server->mouseMovement, QPoint(-30, -25));
}

int main(int argc, char *argv[])
{
    QTemporaryDir home;
    for (const char *variable : {"HOME", "XDG_CONFIG_HOME", "XDG_CONFIG_DIRS", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR"}) {
        qputenv(variable, QFile::encodeName(home.path()));
    }
    qputenv("DBUS_SESSION_BUS_ADDRESS", "disabled:");
    qputenv("no_proxy", "*");
    qputenv("QT_QPA_PLATFORM", "offscreen");

    QApplication app(argc, argv);
    SpiceConnectionTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "spiceconnectiontest.moc"
