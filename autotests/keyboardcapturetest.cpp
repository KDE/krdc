/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "hostpreferences.h"
#include "remoteview.h"
#include "settings.h"

#include <KConfig>

#include <QAction>
#include <QCoreApplication>
#include <QFocusEvent>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMouseEvent>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>
#include <QWheelEvent>

// Scan codes are XKB keycodes: the evdev KEY_* code of linux/input-event-codes.h plus 8
struct Key {
    Qt::Key key = Qt::Key_unknown;
    quint32 scanCode = 0;
    quint32 keysym = 0;
};

static constexpr Key LeftCtrl{Qt::Key_Control, 37, 0xffe3};
static constexpr Key RightCtrl{Qt::Key_Control, 105, 0xffe4};
static constexpr Key LeftShift{Qt::Key_Shift, 50, 0xffe1};
static constexpr Key RightShift{Qt::Key_Shift, 62, 0xffe2};
static constexpr Key KeyA{Qt::Key_A, 38, 0x61};
static constexpr Key KeyShiftA{Qt::Key_A, 38, 0x41};
static constexpr Key KeyC{Qt::Key_C, 54, 0x63};
static constexpr Key KeyReturn{Qt::Key_Return, 36, 0xff0d};

static QString keyEventString(bool press, int key, quint32 scanCode, quint32 keysym)
{
    return QString::asprintf("%s key %#x scan %u keysym %#x", press ? "press" : "release", key, scanCode, keysym);
}

static QString keyEventString(bool press, Key key)
{
    return keyEventString(press, key.key, key.scanCode, key.keysym);
}

static void sendFocus(RemoteView &view, QEvent::Type type)
{
    QFocusEvent event(type);
    QCoreApplication::sendEvent(&view, &event);
}

static void sendKey(RemoteView &view, QEvent::Type type, Key key, Qt::KeyboardModifiers modifiers = Qt::NoModifier, bool autoRepeat = false)
{
    QKeyEvent event(type, key.key, modifiers, key.scanCode, key.keysym, 0, QString(), autoRepeat);
    QCoreApplication::sendEvent(&view, &event);
}

static void sendMouseButton(RemoteView &view, QEvent::Type type, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    const Qt::MouseButtons buttons = (type == QEvent::MouseButtonPress) ? Qt::LeftButton : Qt::NoButton;
    QMouseEvent event(type, QPointF(10, 10), QPointF(10, 10), Qt::LeftButton, buttons, modifiers);
    QCoreApplication::sendEvent(&view, &event);
}

static void sendWheel(RemoteView &view, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    QWheelEvent event(QPointF(10, 10), QPointF(10, 10), QPoint(), QPoint(0, 120), Qt::NoButton, modifiers, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(&view, &event);
}

static bool sendShortcutOverride(RemoteView &view, Qt::Key key, Qt::KeyboardModifiers modifiers)
{
    QKeyEvent event(QEvent::ShortcutOverride, key, modifiers);
    event.ignore();
    QCoreApplication::sendEvent(&view, &event);
    return event.isAccepted();
}

class StubHostPreferences : public HostPreferences
{
    Q_OBJECT

public:
    explicit StubHostPreferences(const KConfigGroup &group)
        : HostPreferences(group, nullptr)
    {
    }

protected:
    QWidget *createProtocolSpecificConfigPage(QWidget *) override
    {
        return nullptr;
    }
};

class RecordingView : public RemoteView
{
    Q_OBJECT

public:
    RecordingView()
    {
        setStatus(Connected);
    }

    HostPreferences *hostPreferences() override
    {
        return &m_prefs;
    }

    QStringList events;

protected:
    bool startConnection() override
    {
        setStatus(Connected);
        return true;
    }
    void startQuittingConnection() override
    {
        setStatus(Disconnected);
    }
    void handleKeyEvent(QKeyEvent *event) override
    {
        events << keyEventString(event->type() == QEvent::KeyPress, event->key(), event->nativeScanCode(), event->nativeVirtualKey());
    }
    void handleWheelEvent(QWheelEvent *) override
    {
        events << QStringLiteral("wheel");
    }
    void handleMouseEvent(QMouseEvent *event) override
    {
        if (event->type() == QEvent::MouseButtonPress) {
            events << QStringLiteral("mouse press");
        }
    }
    void handleLocalClipboardChanged(const QMimeData *) override
    {
    }

private:
    KConfig m_config{QString(), KConfig::SimpleConfig};
    StubHostPreferences m_prefs{m_config.group(QStringLiteral("host"))};
};

class KeyboardCaptureTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void init();

    void hostKeyTap_data();
    void hostKeyTap();
    void hostKeyWithAnotherKey();
    void hostKeyWithPointer_data();
    void hostKeyWithPointer();
    void hostKeyWhileModifierHeld();
    void pendingHostKeyDropped_data();
    void pendingHostKeyDropped();

    void shortcutOverride_data();
    void shortcutOverride();

    void orphanKeyReleaseDropped();
    void unpressesKeysAndModifierPairs_data();
    void unpressesKeysAndModifierPairs();

    void sendTypedKeySynthesizesShift();
};

void KeyboardCaptureTest::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
}

void KeyboardCaptureTest::init()
{
    Settings::setHostKey(Settings::EnumHostKey::RightCtrl);
}

void KeyboardCaptureTest::hostKeyTap_data()
{
    QTest::addColumn<int>("autoRepeats");

    QTest::newRow("tap") << 0;
    QTest::newRow("held with auto-repeat") << 2;
}

void KeyboardCaptureTest::hostKeyTap()
{
    QFETCH(int, autoRepeats);

    RecordingView view;
    sendFocus(view, QEvent::FocusIn);
    QSignalSpy releaseSpy(&view, &RemoteView::keyboardReleaseRequested);

    sendKey(view, QEvent::KeyPress, RightCtrl);
    for (int i = 0; i < autoRepeats; ++i) {
        // X11 sends auto-repeat as release+press pairs with autoRepeat set
        sendKey(view, QEvent::KeyRelease, RightCtrl, Qt::ControlModifier, true);
        sendKey(view, QEvent::KeyPress, RightCtrl, Qt::ControlModifier, true);
    }
    QVERIFY(view.events.isEmpty());
    QCOMPARE(releaseSpy.count(), 0);

    sendKey(view, QEvent::KeyRelease, RightCtrl);
    QVERIFY(view.events.isEmpty());
    QCOMPARE(releaseSpy.count(), 1);
}

void KeyboardCaptureTest::hostKeyWithAnotherKey()
{
    RecordingView view;
    sendFocus(view, QEvent::FocusIn);

    sendKey(view, QEvent::KeyPress, RightCtrl);
    sendKey(view, QEvent::KeyPress, KeyC, Qt::ControlModifier);
    sendKey(view, QEvent::KeyRelease, KeyC, Qt::ControlModifier);
    sendKey(view, QEvent::KeyRelease, RightCtrl);

    const QStringList expected{
        keyEventString(true, RightCtrl),
        keyEventString(true, KeyC),
        keyEventString(false, KeyC),
        keyEventString(false, RightCtrl),
    };
    QCOMPARE(view.events, expected);
}

void KeyboardCaptureTest::hostKeyWithPointer_data()
{
    QTest::addColumn<bool>("wheel");

    QTest::newRow("mouse press") << false;
    QTest::newRow("wheel") << true;
}

void KeyboardCaptureTest::hostKeyWithPointer()
{
    QFETCH(bool, wheel);

    RecordingView view;
    sendFocus(view, QEvent::FocusIn);

    sendKey(view, QEvent::KeyPress, RightCtrl);

    QStringList expected{keyEventString(true, RightCtrl)};
    if (wheel) {
        sendWheel(view, Qt::ControlModifier);
        expected << QStringLiteral("wheel");
    } else {
        sendMouseButton(view, QEvent::MouseButtonPress, Qt::ControlModifier);
        expected << QStringLiteral("mouse press");
    }

    sendKey(view, QEvent::KeyRelease, RightCtrl);
    expected << keyEventString(false, RightCtrl);

    QCOMPARE(view.events, expected);
}

void KeyboardCaptureTest::hostKeyWhileModifierHeld()
{
    RecordingView view;
    sendFocus(view, QEvent::FocusIn);

    sendKey(view, QEvent::KeyPress, LeftShift);
    sendKey(view, QEvent::KeyPress, RightCtrl, Qt::ShiftModifier);
    sendKey(view, QEvent::KeyRelease, RightCtrl, Qt::ShiftModifier);
    sendKey(view, QEvent::KeyRelease, LeftShift);

    const QStringList expected{
        keyEventString(true, LeftShift),
        keyEventString(true, RightCtrl),
        keyEventString(false, RightCtrl),
        keyEventString(false, LeftShift),
    };
    QCOMPARE(view.events, expected);
}

enum DropCause {
    FocusLost,
    ViewOnly,
    Disconnected,
};

void KeyboardCaptureTest::pendingHostKeyDropped_data()
{
    QTest::addColumn<int>("cause");

    QTest::newRow("focus lost") << int(FocusLost);
    QTest::newRow("view only") << int(ViewOnly);
    QTest::newRow("disconnected") << int(Disconnected);
}

void KeyboardCaptureTest::pendingHostKeyDropped()
{
    QFETCH(int, cause);

    RecordingView view;
    sendFocus(view, QEvent::FocusIn);

    sendKey(view, QEvent::KeyPress, RightCtrl);

    if (cause == FocusLost) {
        sendFocus(view, QEvent::FocusOut);
    } else if (cause == ViewOnly) {
        view.setViewOnly(true);
    } else {
        view.startQuitting();
    }

    QVERIFY(view.events.isEmpty());

    // Restoring capture and typing another key must not flush the dropped host key
    if (cause == FocusLost) {
        sendFocus(view, QEvent::FocusIn);
    } else if (cause == ViewOnly) {
        view.setViewOnly(false);
    } else {
        QVERIFY(view.start());
    }

    sendKey(view, QEvent::KeyPress, KeyA);
    sendKey(view, QEvent::KeyRelease, KeyA);

    const QStringList expected{
        keyEventString(true, KeyA),
        keyEventString(false, KeyA),
    };
    QCOMPARE(view.events, expected);
}

void KeyboardCaptureTest::shortcutOverride_data()
{
    QTest::addColumn<int>("hostKey");
    QTest::addColumn<Qt::Key>("key");
    QTest::addColumn<Qt::KeyboardModifiers>("modifiers");
    QTest::addColumn<bool>("expectedAccepted");

    const auto ctrlShift = Qt::ControlModifier | Qt::ShiftModifier;
    QTest::newRow("focus-controls shortcut captured when host key enabled") << int(Settings::EnumHostKey::RightCtrl) << Qt::Key_G << ctrlShift << true;
    QTest::newRow("focus-controls shortcut stays local when host key disabled") << int(Settings::EnumHostKey::NoHostKey) << Qt::Key_G << ctrlShift << false;
    QTest::newRow("other shortcut captured when host key disabled")
        << int(Settings::EnumHostKey::NoHostKey) << Qt::Key_W << Qt::KeyboardModifiers(Qt::ControlModifier) << true;
}

void KeyboardCaptureTest::shortcutOverride()
{
    QFETCH(int, hostKey);
    QFETCH(Qt::Key, key);
    QFETCH(Qt::KeyboardModifiers, modifiers);
    QFETCH(bool, expectedAccepted);

    Settings::setHostKey(hostKey);

    RecordingView view;
    QAction focusControls;
    focusControls.setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+G")));
    view.setFocusControlsAction(&focusControls);
    sendFocus(view, QEvent::FocusIn);

    QCOMPARE(sendShortcutOverride(view, key, modifiers), expectedAccepted);
}

void KeyboardCaptureTest::orphanKeyReleaseDropped()
{
    RecordingView view;
    sendFocus(view, QEvent::FocusIn);

    sendKey(view, QEvent::KeyRelease, KeyReturn);

    QVERIFY(view.events.isEmpty());
}

void KeyboardCaptureTest::unpressesKeysAndModifierPairs_data()
{
    QTest::addColumn<bool>("viewOnly");

    QTest::newRow("focus lost") << false;
    QTest::newRow("view only") << true;
}

void KeyboardCaptureTest::unpressesKeysAndModifierPairs()
{
    QFETCH(bool, viewOnly);

    Settings::setHostKey(Settings::EnumHostKey::NoHostKey);

    RecordingView view;
    sendFocus(view, QEvent::FocusIn);

    sendKey(view, QEvent::KeyPress, LeftCtrl);
    sendKey(view, QEvent::KeyPress, RightCtrl, Qt::ControlModifier);
    sendKey(view, QEvent::KeyPress, KeyA, Qt::ControlModifier);
    view.events.clear();

    if (viewOnly) {
        view.setViewOnly(true);
    } else {
        sendFocus(view, QEvent::FocusOut);
    }

    // Both keys of a left/right modifier pair must be released (bug 171924)
    QStringList actual = view.events;
    QStringList expected{
        keyEventString(false, KeyA),
        keyEventString(false, LeftCtrl),
        keyEventString(false, RightCtrl),
    };
    actual.sort();
    expected.sort();
    QCOMPARE(actual, expected);

    // Repeating focus loss or view-only must not emit duplicate releases
    view.events.clear();
    if (viewOnly) {
        view.setViewOnly(true);
    } else {
        sendFocus(view, QEvent::FocusOut);
    }
    QVERIFY(view.events.isEmpty());
}

void KeyboardCaptureTest::sendTypedKeySynthesizesShift()
{
    RecordingView view;
    sendFocus(view, QEvent::FocusIn);

    QKeyEvent pressA(QEvent::KeyPress, KeyShiftA.key, Qt::ShiftModifier, KeyShiftA.scanCode, KeyShiftA.keysym, 0, QStringLiteral("A"));
    view.sendTypedKey(&pressA);
    sendKey(view, QEvent::KeyRelease, KeyShiftA, Qt::ShiftModifier);
    sendKey(view, QEvent::KeyRelease, RightShift);

    const QStringList expected{
        keyEventString(true, LeftShift),
        keyEventString(true, KeyShiftA),
        keyEventString(false, KeyShiftA),
        keyEventString(false, LeftShift),
    };
    QCOMPARE(view.events, expected);

    // Synthesized Shift must not remain tracked as stuck
    view.events.clear();
    sendFocus(view, QEvent::FocusOut);
    QVERIFY(view.events.isEmpty());
}

QTEST_MAIN(KeyboardCaptureTest)

#include "keyboardcapturetest.moc"
