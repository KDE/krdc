/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "fakespiceserver.h"
#include "hostsettings.h"
#include "remoteviewfactory.h"
#include "settings.h"

#include <KConfig>
#include <KConfigGroup>
#include <KPluginFactory>
#include <KPluginMetaData>

#include <QApplication>
#include <QClipboard>
#include <QFile>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QWheelEvent>

#include <chrono>
#include <functional>
#include <memory>

// Only reached when something is broken, so long enough for a busy machine
static constexpr std::chrono::seconds Timeout{30};

// Stored value of the "resolution" host setting
static constexpr int CustomResolution = 5;

class SpiceConnectionTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void init();
    void cleanup();

    void rejectedPasswordAsksAgain();
    void expiredPasswordInFile();
    void serverNotRunning();
    void keys_data();
    void keys();
    void relativeMouseFromCorner();
    void mouseButtons_data();
    void mouseButtons();
    void wheel();
    void viewOnlySuppressesMouse();
    void fixedResolution();
    void localClipboard();
    void guestClipboard();
    void guestClipboardType_data();
    void guestClipboardType();
    void blockedClipboard_data();
    void blockedClipboard();

private:
    QUrl serverUrl() const;
    void createConnection(const QUrl &url);
    bool connectToServer();
    bool connectToServerWithAgent();
    bool waitForAgentReply();
    void sendKey(quint32 keycode);
    bool waitForInput();
    void sendMouse(QEvent::Type type, const QPointF &position, Qt::MouseButton button = Qt::NoButton);
    void turnWheel(int delta);

    std::unique_ptr<KConfig> m_config;
    RemoteViewFactory *m_factory = nullptr;
    std::unique_ptr<FakeSpiceServer> m_server;
    std::unique_ptr<RemoteConnection> m_connection;
    QStringList m_passwords; // Answers to the next login requests
};

void SpiceConnectionTest::initTestCase()
{
    const auto result = KPluginFactory::instantiatePlugin<RemoteViewFactory>(KPluginMetaData(QStringLiteral(SPICE_PLUGIN_FILE)), this);
    QVERIFY2(result, qPrintable(result.errorText));
    m_factory = result.plugin;
}

void SpiceConnectionTest::init()
{
    Settings::setWalletSupport(false);
    m_config = std::make_unique<KConfig>(QString(), KConfig::SimpleConfig); // In memory
    m_server = std::make_unique<FakeSpiceServer>();
    m_passwords.clear();
}

void SpiceConnectionTest::cleanup()
{
    if (m_connection) {
        m_connection->startQuitting();
        m_connection.reset();
    }
    m_server.reset();
    QApplication::clipboard()->clear();
}

QUrl SpiceConnectionTest::serverUrl() const
{
    return QUrl(QStringLiteral("spice://127.0.0.1:%1").arg(m_server->serverPort()));
}

void SpiceConnectionTest::createConnection(const QUrl &url)
{
    KConfigGroup group = m_config->group(QStringLiteral("host"));
    group.writeEntry("enableAudio", false);
    group.writeEntry("enableMicrophone", false);
    m_connection.reset(m_factory->createConnection(url, group));
    connect(m_connection.get(), &RemoteConnection::loginRequested, this, [this] {
        if (!m_passwords.isEmpty()) {
            m_connection->provideLogin({.user = {}, .domain = {}, .password = m_passwords.takeFirst()}, false);
        }
    });
}

bool SpiceConnectionTest::connectToServer()
{
    createConnection(serverUrl());
    const auto connected = [this] {
        return m_connection->status() == RemoteConnection::Connected;
    };
    // The input channel opens some time after connecting, and drops input until then
    const auto receivesInput = [this] {
        sendKey(96); // F12
        return m_server->scanCodes.endsWith('\xd8');
    };
    if (!m_connection->start() || !QTest::qWaitFor(connected, Timeout) || !QTest::qWaitFor(receivesInput, Timeout) || !waitForInput()) {
        return false;
    }
    m_server->scanCodes.clear();
    return true;
}

bool SpiceConnectionTest::connectToServerWithAgent()
{
    if (!connectToServer()) {
        return false;
    }
    m_server->startAgent();
    const auto agentReady = [this] {
        return m_server->agentReplies > 0;
    };
    return QTest::qWaitFor(agentReady, Timeout) && waitForAgentReply();
}

bool SpiceConnectionTest::waitForAgentReply()
{
    const int before = m_server->agentReplies;
    m_server->pingClient();
    const auto replied = [this, before] {
        return m_server->agentReplies > before;
    };
    return QTest::qWaitFor(replied, Timeout);
}

void SpiceConnectionTest::sendKey(quint32 keycode)
{
    QKeyEvent press(QEvent::KeyPress, Qt::Key_unknown, Qt::NoModifier, keycode, 0, 0);
    QKeyEvent release(QEvent::KeyRelease, Qt::Key_unknown, Qt::NoModifier, keycode, 0, 0);
    m_connection->sendKeyEvent(&press);
    m_connection->sendKeyEvent(&release);
}

// Input arrives in order, so the server has all input sent before once it has this key
bool SpiceConnectionTest::waitForInput()
{
    sendKey(95); // F11
    const bool received = QTest::qWaitFor(
        [this] {
            return m_server->scanCodes.endsWith('\xd7');
        },
        Timeout);
    m_server->scanCodes.chop(2);
    return received;
}

void SpiceConnectionTest::sendMouse(QEvent::Type type, const QPointF &position, Qt::MouseButton button)
{
    QMouseEvent event(type, position, position, button, type == QEvent::MouseButtonPress ? button : Qt::NoButton, Qt::NoModifier);
    m_connection->sendMouseEvent(&event);
}

void SpiceConnectionTest::turnWheel(int delta)
{
    QWheelEvent event({}, {}, {}, {0, delta}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    m_connection->sendWheelEvent(&event);
}

void SpiceConnectionTest::rejectedPasswordAsksAgain()
{
    m_server->requirePassword("right");
    QUrl url = serverUrl();
    url.setPassword(QStringLiteral("wrong"));
    createConnection(url);

    const QSignalSpy errors(m_connection.get(), &RemoteConnection::connectionError);
    m_passwords = {QStringLiteral("typo"), QStringLiteral("right")};
    QVERIFY(m_connection->start());
    QTRY_COMPARE_WITH_TIMEOUT(m_connection->status(), RemoteConnection::Connected, Timeout);
    QCOMPARE(m_passwords, QStringList());
    QCOMPARE(errors.size(), 0);
}

// These passwords only work for a short time, so a new one must not be saved either
void SpiceConnectionTest::expiredPasswordInFile()
{
    Settings::setWalletSupport(true);
    m_server->requirePassword("right");

    QTemporaryDir dir;
    QFile file(dir.filePath(QStringLiteral("console.vv")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("[virt-viewer]\ntype=spice\nhost=127.0.0.1\npassword=expired\nport=" + QByteArray::number(m_server->serverPort()) + '\n');
    file.close();
    const auto connectionFile = m_factory->loadConnectionFile(QUrl::fromLocalFile(file.fileName()));
    QVERIFY(m_factory->importFileSettings(connectionFile.settings, m_config->group(QStringLiteral("host")), nullptr, false));
    createConnection(connectionFile.url);

    const QSignalSpy requests(m_connection.get(), &RemoteConnection::loginRequested);
    m_passwords = {QStringLiteral("right")};
    QVERIFY(m_connection->start());
    QTRY_COMPARE_WITH_TIMEOUT(m_connection->status(), RemoteConnection::Connected, Timeout);
    QCOMPARE(requests.size(), 1);
    QVERIFY(!requests.first().first().value<RemoteConnection::LoginRequest>().canSavePassword);
}

void SpiceConnectionTest::serverNotRunning()
{
    createConnection(serverUrl());
    m_server.reset();

    const QSignalSpy errors(m_connection.get(), &RemoteConnection::connectionError);
    QVERIFY(m_connection->start());
    QTRY_COMPARE_WITH_TIMEOUT(errors.size(), 1, Timeout);
    QCOMPARE(errors.first().first().value<ConnectionError>().title, ConnectionError::networkFailure(ConnectionError::NetworkFailure::Refused, {}).title);
}

void SpiceConnectionTest::keys_data()
{
    QTest::addColumn<quint32>("keycode"); // XKB: evdev KEY_* + 8
    QTest::addColumn<QByteArray>("expected"); // Scan code set 1

    QTest::newRow("letter") << 38u << QByteArray("1e9e");
    QTest::newRow("Left arrow, not keypad 4") << 113u << QByteArray("e04be0cb");
}

void SpiceConnectionTest::keys()
{
    QFETCH(quint32, keycode);
    QFETCH(QByteArray, expected);

    QVERIFY(connectToServer());
    sendKey(keycode);
    QVERIFY(waitForInput());
    QCOMPARE(m_server->scanCodes.toHex(), expected);
}

// The top left corner was mistaken for not knowing the last position, which lost the movement away from it
void SpiceConnectionTest::relativeMouseFromCorner()
{
    QVERIFY(connectToServer());
    sendMouse(QEvent::MouseMove, {40, 30});
    sendMouse(QEvent::MouseMove, {0, 0});
    sendMouse(QEvent::MouseMove, {10, 5});
    QVERIFY(waitForInput());
    QCOMPARE(m_server->mouseMovement, QPoint(-30, -25));
}

void SpiceConnectionTest::mouseButtons_data()
{
    QTest::addColumn<Qt::MouseButton>("button");
    QTest::addColumn<uint>("expected");

    QTest::newRow("left") << Qt::LeftButton << 1u;
    QTest::newRow("right") << Qt::RightButton << 2u;
    QTest::newRow("middle") << Qt::MiddleButton << 4u;
}

void SpiceConnectionTest::mouseButtons()
{
    QFETCH(Qt::MouseButton, button);
    QFETCH(uint, expected);

    QVERIFY(connectToServer());
    sendMouse(QEvent::MouseButtonPress, {40, 30}, button);
    sendMouse(QEvent::MouseButtonRelease, {40, 30}, button);
    QVERIFY(waitForInput());
    QCOMPARE(m_server->buttonStates, (QList<uint>{expected, 0}));
}

void SpiceConnectionTest::wheel()
{
    QVERIFY(connectToServer());
    turnWheel(120);
    QVERIFY(waitForInput());
    QCOMPARE(m_server->wheelMovement, -1);

    turnWheel(-120);
    turnWheel(-120);
    QVERIFY(waitForInput());
    QCOMPARE(m_server->wheelMovement, 1);
}

void SpiceConnectionTest::viewOnlySuppressesMouse()
{
    QVERIFY(connectToServer());
    sendMouse(QEvent::MouseMove, {40, 30});

    m_connection->setViewOnly(true);
    sendMouse(QEvent::MouseMove, {50, 50});
    sendMouse(QEvent::MouseButtonPress, {50, 50}, Qt::LeftButton);
    turnWheel(120);
    m_connection->setViewOnly(false);

    QVERIFY(waitForInput());
    QCOMPARE(m_server->mouseMovement, QPoint());
    QCOMPARE(m_server->buttonStates, QList<uint>());
    QCOMPARE(m_server->wheelMovement, 0);
}

// The guest agent starts with the guest's desktop, often long after connecting
void SpiceConnectionTest::fixedResolution()
{
    KConfigGroup group = m_config->group(QStringLiteral("host"));
    group.writeEntry("resolution", CustomResolution);
    group.writeEntry("width", 1400);
    group.writeEntry("height", 1050);
    QVERIFY(connectToServerWithAgent());
    QTRY_VERIFY_WITH_TIMEOUT(!m_server->requestedSizes.isEmpty(), Timeout);
    QCOMPARE(m_server->requestedSizes.first(), QSize(1400, 1050));
}

void SpiceConnectionTest::localClipboard()
{
    QVERIFY(connectToServerWithAgent());

    QApplication::clipboard()->setText(QStringLiteral("Grüße"));
    QTRY_COMPARE_WITH_TIMEOUT(m_server->clipboardOffers.size(), 1, Timeout);
    QCOMPARE(m_server->clipboardOffers.last(), QList<quint32>{VD_AGENT_CLIPBOARD_UTF8_TEXT});
    m_server->requestClipboard(VD_AGENT_CLIPBOARD_UTF8_TEXT);
    QTRY_COMPARE_WITH_TIMEOUT(m_server->clipboardContents.size(), 1, Timeout);
    QCOMPARE(m_server->clipboardContents.last(), QStringLiteral("Grüße").toUtf8());

    QImage image(2, 1, QImage::Format_RGB32);
    image.setPixel(0, 0, qRgb(0x12, 0x34, 0x56));
    image.setPixel(1, 0, qRgb(0x65, 0x43, 0x21));
    QApplication::clipboard()->setImage(image);
    QTRY_COMPARE_WITH_TIMEOUT(m_server->clipboardOffers.size(), 2, Timeout);
    QCOMPARE(m_server->clipboardOffers.last(), QList<quint32>{VD_AGENT_CLIPBOARD_IMAGE_PNG});
    m_server->requestClipboard(VD_AGENT_CLIPBOARD_IMAGE_PNG);
    QTRY_COMPARE_WITH_TIMEOUT(m_server->clipboardContents.size(), 2, Timeout);
    QCOMPARE(QImage::fromData(m_server->clipboardContents.last(), "PNG").convertToFormat(QImage::Format_RGB32), image);
}

void SpiceConnectionTest::guestClipboard()
{
    QVERIFY(connectToServerWithAgent());
    m_server->offerClipboard({VD_AGENT_CLIPBOARD_UTF8_TEXT});
    QTRY_COMPARE_WITH_TIMEOUT(m_server->clipboardRequests, QList<quint32>{VD_AGENT_CLIPBOARD_UTF8_TEXT}, Timeout);
    m_server->sendClipboard(VD_AGENT_CLIPBOARD_UTF8_TEXT, QStringLiteral("Grüße").toUtf8());
    QTRY_COMPARE_WITH_TIMEOUT(QApplication::clipboard()->text(), QStringLiteral("Grüße"), Timeout);
}

void SpiceConnectionTest::guestClipboardType_data()
{
    QTest::addColumn<QList<quint32>>("offered");
    QTest::addColumn<quint8>("selection");
    QTest::addColumn<QList<quint32>>("requested");

    constexpr quint8 clipboard = VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD;
    QTest::newRow("image rather than its address") << QList<quint32>{VD_AGENT_CLIPBOARD_UTF8_TEXT, VD_AGENT_CLIPBOARD_IMAGE_PNG} << clipboard
                                                   << QList<quint32>{VD_AGENT_CLIPBOARD_IMAGE_PNG};
    QTest::newRow("unsupported format first") << QList<quint32>{VD_AGENT_CLIPBOARD_IMAGE_TIFF, VD_AGENT_CLIPBOARD_IMAGE_BMP} << clipboard
                                              << QList<quint32>{VD_AGENT_CLIPBOARD_IMAGE_BMP};
    QTest::newRow("only selected with the mouse") << QList<quint32>{VD_AGENT_CLIPBOARD_UTF8_TEXT} << quint8(VD_AGENT_CLIPBOARD_SELECTION_PRIMARY)
                                                  << QList<quint32>();
}

void SpiceConnectionTest::guestClipboardType()
{
    QFETCH(QList<quint32>, offered);
    QFETCH(quint8, selection);
    QFETCH(QList<quint32>, requested);

    QVERIFY(connectToServerWithAgent());
    m_server->offerClipboard(offered, selection);
    // One reply for the offer to be handled, one for the request to arrive
    QVERIFY(waitForAgentReply());
    QVERIFY(waitForAgentReply());
    QCOMPARE(m_server->clipboardRequests, requested);
}

void SpiceConnectionTest::blockedClipboard_data()
{
    QTest::addColumn<std::function<void(RemoteConnection *, bool)>>("setBlocked");

    using SetBlocked = std::function<void(RemoteConnection *, bool)>;
    QTest::newRow("sharing off") << SetBlocked([](RemoteConnection *connection, bool blocked) {
        connection->hostSettings()->setClipboardSharing(!blocked);
    });
    QTest::newRow("view only") << SetBlocked([](RemoteConnection *connection, bool blocked) {
        connection->setViewOnly(blocked);
    });
}

void SpiceConnectionTest::blockedClipboard()
{
    QFETCH(std::function<void(RemoteConnection *, bool)>, setBlocked);

    QVERIFY(connectToServerWithAgent());
    QApplication::clipboard()->setText(QStringLiteral("secret"));
    QTRY_COMPARE_WITH_TIMEOUT(m_server->clipboardOffers.size(), 1, Timeout);

    setBlocked(m_connection.get(), true);
    m_server->requestClipboard(VD_AGENT_CLIPBOARD_UTF8_TEXT);
    m_server->offerClipboard({VD_AGENT_CLIPBOARD_UTF8_TEXT});
    QVERIFY(waitForAgentReply());
    QVERIFY(waitForAgentReply());
    QCOMPARE(m_server->clipboardContents, QList<QByteArray>());
    QCOMPARE(m_server->clipboardRequests, QList<quint32>());

    setBlocked(m_connection.get(), false);
    m_server->requestClipboard(VD_AGENT_CLIPBOARD_UTF8_TEXT);
    m_server->offerClipboard({VD_AGENT_CLIPBOARD_UTF8_TEXT});
    QTRY_COMPARE_WITH_TIMEOUT(m_server->clipboardContents.size(), 1, Timeout);
    QTRY_COMPARE_WITH_TIMEOUT(m_server->clipboardRequests.size(), 1, Timeout);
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
