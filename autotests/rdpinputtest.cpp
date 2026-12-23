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
#include <QKeyEvent>
#include <QMouseEvent>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>
#include <QWheelEvent>

#include <chrono>
#include <memory>

// Stored value of RdpHostSettings::Resolution::Custom
static constexpr int CustomResolution = 5;
static constexpr QSize RemoteSize{1000, 500};
static constexpr QSize ScaledViewSize{700, 350};

// Only reached when something is broken, so long enough for a busy machine
static constexpr std::chrono::seconds Timeout{30};

static void sendMouse(RemoteView *view, QEvent::Type type, const QPointF &pos, Qt::MouseButton button)
{
    const Qt::MouseButtons buttons = (type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick) ? Qt::MouseButtons(button) : Qt::NoButton;
    QMouseEvent event(type, pos, pos, button, buttons, Qt::NoModifier);
    QCoreApplication::sendEvent(view, &event);
}

static void sendWheel(RemoteView *view, const QPointF &pos, const QPoint &angleDelta)
{
    QWheelEvent event(pos, pos, QPoint(), angleDelta, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(view, &event);
}

class RdpInputTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void init();
    void scaledPointer_data();
    void scaledPointer();
    void mouseButtons_data();
    void mouseButtons();
    void wheel_data();
    void wheel();
    void viewOnlySuppressesMouseAndWheel();
    void cleanupTestCase();

private:
    bool flushEvents();

    KConfig m_config{QString(), KConfig::SimpleConfig}; // In memory
    std::unique_ptr<FakeRdpServer> m_server;
    std::unique_ptr<QWidget> m_parent;
    std::unique_ptr<RemoteView> m_view;
};

void RdpInputTest::initTestCase()
{
    const auto result = KPluginFactory::instantiatePlugin<RemoteViewFactory>(KPluginMetaData(QStringLiteral(RDP_PLUGIN_FILE)), this);
    QVERIFY2(result, qPrintable(result.errorText));

    KConfigGroup group = m_config.group(QStringLiteral("host"));
    group.writeEntry("resolution", CustomResolution);
    group.writeEntry("width", RemoteSize.width());
    group.writeEntry("height", RemoteSize.height());
    group.writeEntry("sound", 2); // Disabled
    group.writeEntry("securityNLA", false);

    m_server = std::make_unique<FakeRdpServer>();
    m_parent = std::make_unique<QWidget>();
    m_parent->resize(ScaledViewSize);
    const QUrl url(QStringLiteral("rdp://user:password@localhost:%1").arg(m_server->serverPort()));
    m_view.reset(result.plugin->createView(result.plugin->createConnection(url, group), m_parent.get()));

    const QSignalSpy disconnected(m_view->connection(), &RemoteConnection::disconnected);
    const auto finished = [this, &disconnected] {
        return m_view->connection()->status() == RemoteConnection::Connected || !disconnected.isEmpty();
    };
    QVERIFY(m_view->connection()->start());
    QVERIFY(QTest::qWaitFor(finished, Timeout));
    QVERIFY(disconnected.isEmpty());
    QCOMPARE(m_view->connection()->framebufferSize(), RemoteSize);
}

void RdpInputTest::init()
{
    m_view->connection()->setViewOnly(false);
    m_view->enableScaling(false);
    m_server->mouseEvents.clear();
    m_server->keyboardEvents.clear();
}

void RdpInputTest::cleanupTestCase()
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

// Sends F12 after pointer input to know when the server has received everything sent before it
bool RdpInputTest::flushEvents()
{
    m_server->keyboardEvents.clear();
    QKeyEvent press(QEvent::KeyPress, Qt::Key_F12, Qt::NoModifier, 96, 0xffc9, 0);
    QKeyEvent release(QEvent::KeyRelease, Qt::Key_F12, Qt::NoModifier, 96, 0xffc9, 0);
    QCoreApplication::sendEvent(m_view.get(), &press);
    QCoreApplication::sendEvent(m_view.get(), &release);
    return QTest::qWaitFor(
        [this] {
            return m_server->keyboardEvents.endsWith(QStringLiteral("key 58 up"));
        },
        Timeout);
}

void RdpInputTest::scaledPointer_data()
{
    QTest::addColumn<bool>("wheel");
    QTest::addColumn<QPointF>("pos");
    QTest::addColumn<QString>("expected");

    // Regression of 3b16e039: 65.1 * 1000 / 700 = 92.99999999999999, 130.2 * 500 / 350 = 185.99999999999997 in IEEE 754
    QTest::newRow("exact remote pixel does not round down") << false << QPointF(65.1, 130.2) << QStringLiteral("ptr 0800 93,186");
    QTest::newRow("fractional position floors to containing pixel") << false << QPointF(0.6, 349.9) << QStringLiteral("ptr 0800 0,499");
    QTest::newRow("wheel position maps identically when scaled") << true << QPointF(65.1, 130.2) << QStringLiteral("ptr 0278 93,186");
}

void RdpInputTest::scaledPointer()
{
    QFETCH(bool, wheel);
    QFETCH(QPointF, pos);
    QFETCH(QString, expected);

    m_view->enableScaling(true);
    QCOMPARE(m_view->size(), ScaledViewSize);

    if (wheel) {
        sendWheel(m_view.get(), pos, QPoint(0, 120));
    } else {
        sendMouse(m_view.get(), QEvent::MouseMove, pos, Qt::NoButton);
    }

    QVERIFY(flushEvents());
    QCOMPARE(m_server->mouseEvents, QStringList{expected});
}

void RdpInputTest::mouseButtons_data()
{
    QTest::addColumn<QEvent::Type>("type");
    QTest::addColumn<Qt::MouseButton>("button");
    // [MS-RDPBCGR] 2.2.8.1.1.3.1.1.3 (Pointer Event) and 2.2.8.1.1.3.1.1.4 (Extended Pointer Event)
    QTest::addColumn<QString>("expected");

    QTest::newRow("move") << QEvent::MouseMove << Qt::NoButton << QStringLiteral("ptr 0800 100,50");
    QTest::newRow("left press") << QEvent::MouseButtonPress << Qt::LeftButton << QStringLiteral("ptr 9000 100,50");
    QTest::newRow("left release") << QEvent::MouseButtonRelease << Qt::LeftButton << QStringLiteral("ptr 1000 100,50");
    QTest::newRow("left double-click") << QEvent::MouseButtonDblClick << Qt::LeftButton << QStringLiteral("ptr 9000 100,50");
    QTest::newRow("right press") << QEvent::MouseButtonPress << Qt::RightButton << QStringLiteral("ptr a000 100,50");
    QTest::newRow("middle press") << QEvent::MouseButtonPress << Qt::MiddleButton << QStringLiteral("ptr c000 100,50");
    QTest::newRow("back press") << QEvent::MouseButtonPress << Qt::BackButton << QStringLiteral("ext 8001 100,50");
    QTest::newRow("back release") << QEvent::MouseButtonRelease << Qt::BackButton << QStringLiteral("ext 0001 100,50");
    QTest::newRow("forward press") << QEvent::MouseButtonPress << Qt::ForwardButton << QStringLiteral("ext 8002 100,50");
}

void RdpInputTest::mouseButtons()
{
    QFETCH(QEvent::Type, type);
    QFETCH(Qt::MouseButton, button);
    QFETCH(QString, expected);

    sendMouse(m_view.get(), type, QPointF(100.0, 50.0), button);

    QVERIFY(flushEvents());
    QCOMPARE(m_server->mouseEvents, QStringList{expected});
}

void RdpInputTest::wheel_data()
{
    QTest::addColumn<QPoint>("angleDelta");
    // [MS-RDPBCGR] 2.2.8.1.1.3.1.1.3: 9-bit two's complement rotation with PTRFLAGS_WHEEL (0x0200) or PTRFLAGS_HWHEEL (0x0400)
    QTest::addColumn<QStringList>("expected");

    QTest::newRow("vertical up") << QPoint(0, 120) << QStringList{QStringLiteral("ptr 0278 100,50")};
    QTest::newRow("vertical down") << QPoint(0, -120) << QStringList{QStringLiteral("ptr 0388 100,50")};
    QTest::newRow("horizontal left") << QPoint(120, 0) << QStringList{QStringLiteral("ptr 0588 100,50")};
    QTest::newRow("horizontal right") << QPoint(-120, 0) << QStringList{QStringLiteral("ptr 0478 100,50")};
    QTest::newRow("vertical delta clamped to -255") << QPoint(0, -400) << QStringList{QStringLiteral("ptr 0301 100,50")};
    QTest::newRow("horizontal delta clamped to 255") << QPoint(-400, 0) << QStringList{QStringLiteral("ptr 04ff 100,50")};
    QTest::newRow("zero delta sends nothing") << QPoint(0, 0) << QStringList{};
}

void RdpInputTest::wheel()
{
    QFETCH(QPoint, angleDelta);
    QFETCH(QStringList, expected);

    sendWheel(m_view.get(), QPointF(100.0, 50.0), angleDelta);

    QVERIFY(flushEvents());
    QEXPECT_FAIL("horizontal left", "RdpSession sends positive Qt angleDelta().x() without PTR_FLAGS_WHEEL_NEGATIVE", Continue);
    QEXPECT_FAIL("horizontal right", "RdpSession sends negative Qt angleDelta().x() with PTR_FLAGS_WHEEL_NEGATIVE", Continue);
    QEXPECT_FAIL("horizontal delta clamped to 255", "RdpSession sends negative Qt angleDelta().x() with PTR_FLAGS_WHEEL_NEGATIVE", Continue);
    QCOMPARE(m_server->mouseEvents, expected);
}

void RdpInputTest::viewOnlySuppressesMouseAndWheel()
{
    m_view->connection()->setViewOnly(true);
    sendMouse(m_view.get(), QEvent::MouseMove, QPointF(10.0, 20.0), Qt::NoButton);
    sendMouse(m_view.get(), QEvent::MouseButtonPress, QPointF(10.0, 20.0), Qt::LeftButton);
    sendMouse(m_view.get(), QEvent::MouseButtonRelease, QPointF(10.0, 20.0), Qt::LeftButton);
    sendMouse(m_view.get(), QEvent::MouseButtonDblClick, QPointF(10.0, 20.0), Qt::LeftButton);
    sendWheel(m_view.get(), QPointF(10.0, 20.0), QPoint(0, 120));
    m_view->connection()->setViewOnly(false);

    QVERIFY(flushEvents());
    QCOMPARE(m_server->mouseEvents, QStringList{});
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
    RdpInputTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "rdpinputtest.moc"
