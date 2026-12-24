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
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>

#include <chrono>
#include <memory>

// Stored values of the "keyboardLayout" host setting
static constexpr int German = 3;
static constexpr int AutoLayout = 37;
static constexpr int SendAsText = 39;

// Only reached when something is broken, so long enough for a busy machine
static constexpr std::chrono::seconds Timeout{30};

// A key press or release, or text from the input method, as Qt delivers it
struct Input {
    QEvent::Type type;
    QString text;
    Qt::Key key = Qt::Key_unknown;
    quint32 keycode = 0; // XKB: the KEY_* code of linux/input-event-codes.h plus 8
    quint32 keysym = 0;
    Qt::KeyboardModifiers modifiers = Qt::NoModifier;
};

struct Key {
    Qt::Key key = Qt::Key_unknown;
    quint32 keycode = 0;
    quint32 keysym = 0;
    QString text;
};

static Input press(const Key &key, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    return {QEvent::KeyPress, key.text, key.key, key.keycode, key.keysym, modifiers};
}

static Input release(const Key &key, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    return {QEvent::KeyRelease, key.text, key.key, key.keycode, key.keysym, modifiers};
}

static Input commit(const QString &text)
{
    return {QEvent::InputMethod, text};
}

static void send(RemoteView *view, const Input &input)
{
    if (input.type == QEvent::InputMethod) {
        QInputMethodEvent event;
        event.setCommitString(input.text);
        QCoreApplication::sendEvent(view, &event);
    } else {
        QKeyEvent event(input.type, input.key, input.modifiers, input.keycode, input.keysym, 0, input.text);
        QCoreApplication::sendEvent(view, &event);
    }
}

class RdpKeyboardTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void announcedLayout_data();
    void announcedLayout();
    void autoLayout_data();
    void autoLayout();
    void sentEvents_data();
    void sentEvents();
    void typeText();
    void viewOnlyInputMethod();
    void cleanup();

private:
    bool connectView(int keyboardLayout);
    QString receivedEvents();

    RemoteViewFactory *m_factory = nullptr;
    KConfig m_config{QString(), KConfig::SimpleConfig}; // In memory
    std::unique_ptr<FakeRdpServer> m_server;
    std::unique_ptr<RemoteView> m_view;
};

void RdpKeyboardTest::initTestCase()
{
    const auto result = KPluginFactory::instantiatePlugin<RemoteViewFactory>(KPluginMetaData(QStringLiteral(RDP_PLUGIN_FILE)), this);
    QVERIFY2(result, qPrintable(result.errorText));
    m_factory = result.plugin;
}

void RdpKeyboardTest::cleanup()
{
    // A view that is still connecting stops its session in the thread pool. Without a server it can't wait for an answer.
    m_view->connection()->startQuitting();
    m_server.reset();
    QThreadPool::globalInstance()->waitForDone();
    m_view.reset();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    qunsetenv("XKB_DEFAULT_LAYOUT");
    qunsetenv("XKB_DEFAULT_VARIANT");
}

bool RdpKeyboardTest::connectView(int keyboardLayout)
{
    KConfigGroup group = m_config.group(QStringLiteral("host"));
    group.writeEntry("keyboardLayout", keyboardLayout);
    group.writeEntry("resolution", 0); // Fixed size, whatever the screen
    group.writeEntry("sound", 2); // Disabled
    group.writeEntry("securityNLA", false);

    m_server = std::make_unique<FakeRdpServer>();
    const QUrl url(QStringLiteral("rdp://user:password@localhost:%1").arg(m_server->serverPort()));
    m_view.reset(m_factory->createView(m_factory->createConnection(url, group), nullptr));
    const QSignalSpy disconnected(m_view->connection(), &RemoteConnection::disconnected);
    const auto finished = [this, &disconnected] {
        return m_view->connection()->status() == RemoteConnection::Connected || !disconnected.isEmpty();
    };
    return m_view->connection()->start() && QTest::qWaitFor(finished, Timeout) && disconnected.isEmpty();
}

// Ends the input with F12, which every layout sends as a key, to know when the server has received it all
QString RdpKeyboardTest::receivedEvents()
{
    const Key f12{Qt::Key_F12, 96, 0xffc9, {}};
    send(m_view.get(), press(f12));
    send(m_view.get(), release(f12));
    const QStringList &events = m_server->keyboardEvents;
    const auto received = [&events] {
        return events.endsWith(QStringLiteral("key 58 up"));
    };
    if (!QTest::qWaitFor(received, Timeout)) {
        return QStringLiteral("F12 not received");
    }
    return events.first(events.size() - 2).join(QStringLiteral(", "));
}

void RdpKeyboardTest::announcedLayout_data()
{
    QTest::addColumn<int>("layout");
    QTest::addColumn<quint32>("expected"); // See "Windows language and input locale identifiers"

    QTest::newRow("layout the server has") << German << 0x407u;
    QTest::newRow("send as text") << SendAsText << 0x409u; // US, as the keys sent for shortcuts are
}

void RdpKeyboardTest::announcedLayout()
{
    QFETCH(int, layout);
    QFETCH(quint32, expected);

    QVERIFY(connectView(layout));
    QCOMPARE(m_server->keyboardLayout, expected);
}

void RdpKeyboardTest::autoLayout_data()
{
    QTest::addColumn<QByteArray>("xkbLayout");
    QTest::addColumn<QByteArray>("xkbVariant");
    QTest::addColumn<quint32>("expectedLayout");
    QTest::addColumn<bool>("expectedSendAsText");

    QTest::newRow("German") << QByteArrayLiteral("de") << QByteArray() << 0x407u << false;
    QTest::newRow("German variant") << QByteArrayLiteral("de") << QByteArrayLiteral("nodeadkeys") << 0x407u << false;
    QTest::newRow("US Dvorak") << QByteArrayLiteral("us") << QByteArrayLiteral("dvorak") << 0x10409u << false;
    QTest::newRow("Swiss French") << QByteArrayLiteral("ch") << QByteArrayLiteral("fr") << 0x100cu << false;
    QTest::newRow("US Colemak") << QByteArrayLiteral("us") << QByteArrayLiteral("colemak") << 0x409u << true;
    QTest::newRow("Turkish F") << QByteArrayLiteral("tr") << QByteArrayLiteral("f") << 0x409u << true;
    QTest::newRow("unknown layout") << QByteArrayLiteral("xx") << QByteArray() << 0x409u << true;
    QTest::newRow("empty layout") << QByteArray() << QByteArray() << 0x409u << false;
}

void RdpKeyboardTest::autoLayout()
{
    QFETCH(QByteArray, xkbLayout);
    QFETCH(QByteArray, xkbVariant);
    QFETCH(quint32, expectedLayout);
    QFETCH(bool, expectedSendAsText);

    if (!xkbLayout.isEmpty()) {
        qputenv("XKB_DEFAULT_LAYOUT", xkbLayout);
    }
    if (!xkbVariant.isEmpty()) {
        qputenv("XKB_DEFAULT_VARIANT", xkbVariant);
    }

    QVERIFY(connectView(AutoLayout));
    QCOMPARE(m_server->keyboardLayout, expectedLayout);

    const Key letterA{Qt::Key_A, 38, 0x61, QStringLiteral("a")};
    send(m_view.get(), press(letterA));
    send(m_view.get(), release(letterA));
    const QString expectedEvent = expectedSendAsText ? QStringLiteral("text U+0061 down, text U+0061 up") : QStringLiteral("key 1e down, key 1e up");
    QCOMPARE(receivedEvents(), expectedEvent);
}

void RdpKeyboardTest::sentEvents_data()
{
    QTest::addColumn<int>("layout");
    QTest::addColumn<QList<Input>>("inputs");
    // Keys are PC/AT set 1 scan codes, see [MS-RDPBCGR] 2.2.8.1.1.3.1.1.1. With SendAsText, the server uses a US layout.
    QTest::addColumn<QString>("expected");

    const Key ctrl{Qt::Key_Control, 37, 0xffe3, {}};
    const Key shift{Qt::Key_Shift, 50, 0xffe1, {}};
    const Key alt{Qt::Key_Alt, 64, 0xffe9, {}};
    const Key altGr{Qt::Key_AltGr, 108, 0xfe03, {}};
    const Key space{Qt::Key_Space, 65, 0x20, QStringLiteral(" ")};
    const Key germanZ{Qt::Key_Z, 29, 0x7a, QStringLiteral("z")};
    const Key colemakF{Qt::Key_F, 26, 0x66, QStringLiteral("f")};
    const Key colemakCtrlShiftF{Qt::Key_F, 26, 0x46, QStringLiteral("\x06")};
    const Key colemakBackspace{Qt::Key_Backspace, 66, 0xff08, QStringLiteral("\b")};
    const Key neoCapitalO{Qt::Key_Odiaeresis, 53, 0xd6, QStringLiteral("Ö")};
    const Key bepoEuro{Qt::Key(0x20ac), 41, 0x20ac, QStringLiteral("€")};
    const Key bepoQuestion{Qt::Key_Question, 57, 0x3f, QStringLiteral("?")};
    const Key bepoApostrophe{Qt::Key_Apostrophe, 57, 0x27, QStringLiteral("'")}; // The same key without Shift
    const auto ctrlShift = Qt::ControlModifier | Qt::ShiftModifier;

    QTest::newRow("layout the server has") << German << QList<Input>{press(germanZ), release(germanZ)} << QStringLiteral("key 15 down, key 15 up");
    QTest::newRow("letter") << SendAsText << QList<Input>{press(colemakF), release(colemakF)} << QStringLiteral("text U+0066 down, text U+0066 up");
    QTest::newRow("capital the US layout lacks") << SendAsText
                                                 << QList<Input>{press(shift),
                                                                 press(neoCapitalO, Qt::ShiftModifier),
                                                                 release(neoCapitalO, Qt::ShiftModifier),
                                                                 release(shift, Qt::ShiftModifier)}
                                                 << QStringLiteral("key 2a down, text U+00D6 down, text U+00D6 up, key 2a up");
    QTest::newRow("AltGr only chooses the character") << SendAsText << QList<Input>{press(altGr), press(bepoEuro), release(bepoEuro), release(altGr)}
                                                      << QStringLiteral("text U+20AC down, text U+20AC up");
    QTest::newRow("space presses buttons") << SendAsText << QList<Input>{press(space), release(space)} << QStringLiteral("key 39 down, key 39 up");
    QTest::newRow("Backspace on Caps Lock") << SendAsText << QList<Input>{press(colemakBackspace), release(colemakBackspace)}
                                            << QStringLiteral("key 0e down, key 0e up");
    QTest::newRow("Alt+F") << SendAsText
                           << QList<Input>{press(alt), press(colemakF, Qt::AltModifier), release(colemakF, Qt::AltModifier), release(alt, Qt::AltModifier)}
                           << QStringLiteral("key 38 down, key 21 down, key 21 up, key 38 up");
    QTest::newRow("Ctrl+Shift+F") << SendAsText
                                  << QList<Input>{press(ctrl),
                                                  press(shift, Qt::ControlModifier),
                                                  press(colemakCtrlShiftF, ctrlShift),
                                                  release(colemakCtrlShiftF, ctrlShift),
                                                  release(shift, ctrlShift),
                                                  release(ctrl, Qt::ControlModifier)}
                                  << QStringLiteral("key 1d down, key 2a down, key 21 down, key 21 up, key 2a up, key 1d up");
    QTest::newRow("Ctrl+? with Shift released first") << SendAsText
                                                      << QList<Input>{press(ctrl),
                                                                      press(shift, Qt::ControlModifier),
                                                                      press(bepoQuestion, ctrlShift),
                                                                      release(shift, ctrlShift),
                                                                      release(bepoApostrophe, Qt::ControlModifier),
                                                                      release(ctrl, Qt::ControlModifier)}
                                                      << QStringLiteral("key 1d down, key 2a down, key 35 down, key 2a up, key 35 up, key 1d up");
    // The protocol has room for one UTF-16 code unit
    QTest::newRow("emoji from the input method") << SendAsText << QList<Input>{commit(QStringLiteral("😀"))}
                                                 << QStringLiteral("text U+D83D down, text U+D83D up, text U+DE00 down, text U+DE00 up");
}

void RdpKeyboardTest::sentEvents()
{
    QFETCH(int, layout);
    QFETCH(QList<Input>, inputs);
    QFETCH(QString, expected);

    QVERIFY(connectView(layout));
    for (const Input &input : inputs) {
        send(m_view.get(), input);
    }
    QCOMPARE(receivedEvents(), expected);
}

void RdpKeyboardTest::typeText()
{
    // A scan-code layout still types text as Unicode, except Enter and Tab
    QVERIFY(connectView(German));

    QSignalSpy finished(m_view->connection(), &RemoteConnection::typingFinished);
    m_view->connection()->typeText(QStringLiteral("z\té\n😀\x01"));
    QVERIFY(QTest::qWaitFor(
        [&finished] {
            return !finished.isEmpty();
        },
        Timeout));

    QCOMPARE(finished.count(), 1);
    QCOMPARE(finished.first().first().toInt(), 1);
    QCOMPARE(receivedEvents(),
             QStringLiteral("text U+007A down, text U+007A up, "
                            "key 0f down, key 0f up, "
                            "text U+00E9 down, text U+00E9 up, "
                            "key 1c down, key 1c up, "
                            "text U+D83D down, text U+D83D up, text U+DE00 down, text U+DE00 up"));
}

void RdpKeyboardTest::viewOnlyInputMethod()
{
    QVERIFY(connectView(SendAsText));
    m_view->connection()->setViewOnly(true);
    send(m_view.get(), commit(QStringLiteral("é")));
    m_view->connection()->setViewOnly(false);
    QCOMPARE(receivedEvents(), QString());
}

int main(int argc, char *argv[])
{
    // FreeRDP finds the user's files without QStandardPaths, so test mode is not enough
    QTemporaryDir home;
    for (const char *variable : {"HOME", "XDG_CONFIG_HOME", "XDG_CONFIG_DIRS", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR"}) {
        qputenv(variable, QFile::encodeName(home.path()));
    }
    // Take the system layout from the XKB variables only
    qunsetenv("XDG_CURRENT_DESKTOP");
    qunsetenv("XKB_DEFAULT_LAYOUT");
    qunsetenv("XKB_DEFAULT_VARIANT");
    qputenv("DBUS_SESSION_BUS_ADDRESS", "disabled:");
    qputenv("no_proxy", "*");
    qputenv("QT_QPA_PLATFORM", "offscreen");

    QApplication app(argc, argv);
    RdpKeyboardTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "rdpkeyboardtest.moc"
