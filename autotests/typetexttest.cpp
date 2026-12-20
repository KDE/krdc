/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "remoteview.h"

#include <QKeyEvent>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>

// Scan codes are XKB keycodes: the evdev KEY_* code of linux/input-event-codes.h plus 8
static QString keyEvent(bool press, int key, quint32 scanCode, quint32 keysym)
{
    return QString::asprintf("%s key %#x scan %u keysym %#x", press ? "press" : "release", key, scanCode, keysym);
}

// A connected view that records the key events it would send to the server.
class RecordingView : public RemoteView
{
public:
    RecordingView()
    {
        setStatus(Connected);
    }

    HostPreferences *hostPreferences() override
    {
        return nullptr;
    }

    QStringList events;

protected:
    bool startConnection() override
    {
        return true;
    }
    void startQuittingConnection() override
    {
    }
    void handleKeyEvent(QKeyEvent *event) override
    {
        events << ::keyEvent(event->type() == QEvent::KeyPress, event->key(), event->nativeScanCode(), event->nativeVirtualKey());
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
};

class TypeTextTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void typeText_data();
    void typeText();
};

static QStringList click(int key, quint32 scanCode, quint32 keysym)
{
    return {keyEvent(true, key, scanCode, keysym), keyEvent(false, key, scanCode, keysym)};
}

void TypeTextTest::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
}

void TypeTextTest::typeText_data()
{
    QTest::addColumn<QString>("text");
    QTest::addColumn<QStringList>("expectedEvents");
    QTest::addColumn<int>("expectedSkipped");

    QTest::newRow("lower case letter") << QStringLiteral("a") << click(Qt::Key_A, 38, 0x61) << 0;
    QTest::newRow("end of digit row") << QStringLiteral("=") << click(Qt::Key_Equal, 21, 0x3d) << 0;
    QTest::newRow("end of top letter row") << QStringLiteral("]") << click(Qt::Key_BracketRight, 35, 0x5d) << 0;
    QTest::newRow("grave accent") << QStringLiteral("`") << click(Qt::Key_QuoteLeft, 49, 0x60) << 0;
    QTest::newRow("backslash") << QStringLiteral("\\") << click(Qt::Key_Backslash, 51, 0x5c) << 0;
    QTest::newRow("end of bottom row") << QStringLiteral("/") << click(Qt::Key_Slash, 61, 0x2f) << 0;
    QTest::newRow("shifted symbol") << QStringLiteral("!")
                                    << QStringList{keyEvent(true, Qt::Key_Shift, 50, 0xffe1),
                                                   keyEvent(true, Qt::Key_Exclam, 10, 0x21),
                                                   keyEvent(false, Qt::Key_Exclam, 10, 0x21),
                                                   keyEvent(false, Qt::Key_Shift, 50, 0xffe1)}
                                    << 0;
    QTest::newRow("new line") << QStringLiteral("\n") << click(Qt::Key_Return, 36, 0xff0d) << 0;
    // Its low byte is 'a'
    QTest::newRow("non-ASCII") << QStringLiteral("\u0161") << QStringList() << 1;
    QTest::newRow("NUL") << QString(QChar(0)) << QStringList() << 1;
}

void TypeTextTest::typeText()
{
    QFETCH(QString, text);
    QFETCH(QStringList, expectedEvents);
    QFETCH(int, expectedSkipped);

    RecordingView view;
    QSignalSpy finished(&view, &RemoteView::typingFinished);
    view.typeText(text);
    if (finished.isEmpty()) {
        QVERIFY(finished.wait());
    }

    QCOMPARE(view.events, expectedEvents);
    QCOMPARE(finished.count(), 1);
    QCOMPARE(finished.first().first().toInt(), expectedSkipped);
}

QTEST_MAIN(TypeTextTest)

#include "typetexttest.moc"
