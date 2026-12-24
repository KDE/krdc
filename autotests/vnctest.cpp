/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "fakevncserver.h"
#include "hostsettings.h"
#include "remoteviewfactory.h"
#include "settings.h"

#include <KConfig>
#include <KConfigGroup>
#include <KPasswordDialog>
#include <KPluginFactory>
#include <KPluginMetaData>

#include <QApplication>
#include <QClipboard>
#include <QFile>
#include <QFocusEvent>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QScrollArea>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QWheelEvent>
#include <qpa/qwindowsysteminterface.h>

#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>

// Only reached when something is broken, so long enough for a busy machine
static constexpr std::chrono::seconds Timeout{30};

// Stored 1-based values of the "quality" host setting
static constexpr int QualityMedium = 2;
static constexpr int QualityLow = 3;
static constexpr int QualityCustom = 4;

// Stored values of the "colorDepth" host setting
static constexpr int ColorDepthAuto = 0;
static constexpr int ColorDepthTrueColor24 = 1;
static constexpr int ColorDepthLowColor8 = 3;

struct KeyInput {
    QEvent::Type type = QEvent::None;
    Qt::Key key = Qt::Key_unknown;
    quint32 scanCode = 0; // XKB keycode: evdev KEY_* + 8
    quint32 keysym = 0;
    Qt::KeyboardModifiers modifiers = Qt::NoModifier;
    bool autoRepeat = false;
    bool spontaneous = false;
};

static void sendKey(RemoteView *view, const KeyInput &input)
{
    if (input.spontaneous) {
        QWindowSystemInterface::handleExtendedKeyEvent(view->windowHandle(),
                                                       input.type,
                                                       input.key,
                                                       input.modifiers,
                                                       input.scanCode,
                                                       input.keysym,
                                                       0,
                                                       QString(),
                                                       input.autoRepeat);
        QWindowSystemInterface::flushWindowSystemEvents();
    } else {
        QKeyEvent event(input.type, input.key, input.modifiers, input.scanCode, input.keysym, 0, QString(), input.autoRepeat);
        QCoreApplication::sendEvent(view, &event);
    }
}

static void sendMouseMove(RemoteView *view, const QPointF &pos)
{
    QMouseEvent event(QEvent::MouseMove, pos, pos, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(view, &event);
}

static void sendWheel(RemoteView *view, const QPointF &pos, const QPoint &angleDelta)
{
    QWheelEvent event(pos, pos, QPoint(), angleDelta, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(view, &event);
}

class VncTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void cleanup();

    void rejectedPasswordAsksAgain();
    void cancelPassword();
    void loginKeepsAddress();
    void shortPortExpansion_data();
    void shortPortExpansion();
    void keyboardEvents_data();
    void keyboardEvents();
    void typeText();
    void qemuExtendedKeys();
    void scaledPointerMapping();
    void wheelScrolling();
    void clipboardPasswordHint_data();
    void clipboardPasswordHint();
    void serverClipboard();
    void colorDepthAndQuality_data();
    void colorDepthAndQuality();
    void liveQualityUpdate();
    void viewOnlyKeepsCursorVisible();
    void remoteCursor();
    void remoteCursorScalesWithView();
    void cursorMovedAtServer();
#if SUPPORT_DESKTOP_RESIZE
    void resizeDesktop();
#endif

private:
    bool startWithWrongPassword();
    KPasswordDialog *waitForPasswordDialog();
    bool connectView(const FakeVncServer::Options &options = {}, const std::function<void(KConfigGroup &)> &configure = {});
    QString receivedKeyEvents();
    bool flushPointerEvents();
    bool waitForCursor(Qt::CursorShape shape);

    RemoteViewFactory *m_factory = nullptr;
    KConfig m_config{QString(), KConfig::SimpleConfig}; // In memory
    std::unique_ptr<FakeVncServer> m_server;
    std::unique_ptr<QScrollArea> m_window;
    std::unique_ptr<RemoteView> m_view;
};

void VncTest::initTestCase()
{
    const auto result = KPluginFactory::instantiatePlugin<RemoteViewFactory>(KPluginMetaData(QStringLiteral(VNC_PLUGIN_FILE)), this);
    QVERIFY2(result, qPrintable(result.errorText));
    m_factory = result.plugin;
    Settings::setWalletSupport(false); // Never use the keychain
}

void VncTest::cleanup()
{
    if (m_view) {
        m_view->connection()->startQuitting();
        m_view.reset();
    }
    m_window.reset();
    if (m_server) {
        QVERIFY(QTest::qWaitFor(
            [this] {
                return !m_server->hasClient();
            },
            Timeout));
        m_server.reset();
    }
    m_config.deleteGroup(QStringLiteral("host"));
    Settings::setVncResizeDesktop(false);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

bool VncTest::connectView(const FakeVncServer::Options &options, const std::function<void(KConfigGroup &)> &configure)
{
    m_config.deleteGroup(QStringLiteral("host"));
    KConfigGroup group = m_config.group(QStringLiteral("host"));
    if (configure) {
        configure(group);
    }

    m_server = std::make_unique<FakeVncServer>(options);
    const QUrl url(QStringLiteral("vnc://127.0.0.1:%1").arg(m_server->serverPort()));
    m_view.reset(m_factory->createView(m_factory->createConnection(url, group), nullptr));
    const QSignalSpy disconnected(m_view->connection(), &RemoteConnection::disconnected);
    const auto finished = [this, &disconnected] {
        return m_view->connection()->status() == RemoteConnection::Connected || !disconnected.isEmpty();
    };
    if (!m_view->connection()->start() || !QTest::qWaitFor(finished, Timeout) || !disconnected.isEmpty()) {
        return false;
    }

    // Give the view focus so Tab/Backtab go to the remote desktop instead of local focus traversal
    QFocusEvent focusIn(QEvent::FocusIn);
    QCoreApplication::sendEvent(m_view.get(), &focusIn);
    return true;
}

bool VncTest::startWithWrongPassword()
{
    m_server = std::make_unique<FakeVncServer>(FakeVncServer::Options{.password = QByteArrayLiteral("secret")});
    const QUrl url(QStringLiteral("vnc://:wrong@127.0.0.1:%1").arg(m_server->serverPort()));
    m_view.reset(m_factory->createView(m_factory->createConnection(url, m_config.group(QStringLiteral("host"))), nullptr));
    return m_view->connection()->start();
}

KPasswordDialog *VncTest::waitForPasswordDialog()
{
    KPasswordDialog *visible = nullptr;
    const auto finished = [this, &visible] {
        const auto dialogs = m_view->findChildren<KPasswordDialog *>();
        const auto it = std::ranges::find_if(dialogs, &QWidget::isVisible);
        visible = it == dialogs.end() ? nullptr : *it;
        return visible || m_view->connection()->isQuitting();
    };
    return QTest::qWaitFor(finished, Timeout) ? visible : nullptr;
}

void VncTest::rejectedPasswordAsksAgain()
{
    QVERIFY(startWithWrongPassword());
    const QSignalSpy errors(m_view->connection(), &RemoteConnection::connectionError);

    for (const QString &password : {QStringLiteral("typo"), QStringLiteral("secret")}) {
        KPasswordDialog *dialog = waitForPasswordDialog();
        QVERIFY(dialog);
        dialog->setPassword(password);
        dialog->accept();
    }

    QTRY_VERIFY_WITH_TIMEOUT(m_view->connection()->status() == RemoteConnection::Connected || m_view->connection()->isQuitting(), Timeout);
    QCOMPARE(m_view->connection()->status(), RemoteConnection::Connected);
    QCOMPARE(errors.size(), 0);
}

void VncTest::cancelPassword()
{
    QVERIFY(startWithWrongPassword());
    const QSignalSpy errors(m_view->connection(), &RemoteConnection::connectionError);

    KPasswordDialog *dialog = waitForPasswordDialog();
    QVERIFY(dialog);
    const int connections = m_server->connectionCount();
    dialog->reject();

    QVERIFY(m_view->connection()->isQuitting());
    QVERIFY(m_view->connection()->canceledByUser()); // or the tab offers to connect again
    QVERIFY(QTest::qWaitFor(
        [this] {
            return !m_server->hasClient();
        },
        Timeout));
    QCOMPARE(m_server->connectionCount(), connections);
    QCOMPARE(errors.size(), 0);
}

void VncTest::loginKeepsAddress()
{
    m_server = std::make_unique<FakeVncServer>(FakeVncServer::Options{.password = QByteArrayLiteral("secret")});
    const QUrl url(QStringLiteral("vnc://alice%2Badmin:secret@127.0.0.1:%1").arg(m_server->serverPort()));
    m_view.reset(m_factory->createView(m_factory->createConnection(url, m_config.group(QStringLiteral("host"))), nullptr));
    QVERIFY(m_view->connection()->start());
    QTRY_COMPARE_WITH_TIMEOUT(m_view->connection()->status(), RemoteConnection::Connected, Timeout);

    QCOMPARE(m_view->connection()->url(), url);
}

// Ends the input with a synthetic F12 so we know when the server has received every prior key
QString VncTest::receivedKeyEvents()
{
    sendKey(m_view.get(), {QEvent::KeyPress, Qt::Key_F12, 96, 0xffc9});
    sendKey(m_view.get(), {QEvent::KeyRelease, Qt::Key_F12, 96, 0xffc9});
    const QStringList &events = m_server->keyboardEvents;
    const auto received = [&events] {
        return events.endsWith(QStringLiteral("sym 0xffc9 up"));
    };
    if (!QTest::qWaitFor(received, Timeout)) {
        return QStringLiteral("F12 not received");
    }
    return events.first(events.size() - 2).join(QStringLiteral(", "));
}

bool VncTest::flushPointerEvents()
{
    sendMouseMove(m_view.get(), QPointF(0, 0));
    const FakeVncServer::PointerEvent sentinel{0, 0, 0};
    const auto received = [this, sentinel] {
        return !m_server->pointerEvents.isEmpty() && m_server->pointerEvents.constLast() == sentinel;
    };
    if (!QTest::qWaitFor(received, Timeout)) {
        return false;
    }
    m_server->pointerEvents.removeLast();
    return true;
}

// Keeps moving the pointer, as the server reports where its cursor is when it starts to send shapes
bool VncTest::waitForCursor(Qt::CursorShape shape)
{
    return QTest::qWaitFor(
        [this, shape] {
            sendMouseMove(m_view.get(), QPointF(10, 10));
            return m_view->cursor().shape() == shape;
        },
        Timeout);
}

void VncTest::shortPortExpansion_data()
{
    QTest::addColumn<QUrl>("url");
    QTest::addColumn<int>("expectedPort");

    QTest::newRow("missing port") << QUrl(QStringLiteral("vnc://127.0.0.1")) << 5900;
    QTest::newRow("display 99") << QUrl(QStringLiteral("vnc://127.0.0.1:99")) << 5999;
    QTest::newRow("explicit port 100") << QUrl(QStringLiteral("vnc://127.0.0.1:100")) << 100;
}

void VncTest::shortPortExpansion()
{
    QFETCH(QUrl, url);
    QFETCH(int, expectedPort);

    KConfigGroup group = m_config.group(QStringLiteral("host"));
    m_view.reset(m_factory->createView(m_factory->createConnection(url, group), nullptr));
    QCOMPARE(m_view->connection()->port(), expectedPort);
}

void VncTest::keyboardEvents_data()
{
    QTest::addColumn<QList<KeyInput>>("inputs");
    QTest::addColumn<QString>("expected");

    // Shift+Tab produces Key_Backtab with ISO_Left_Tab (0xfe20); VNC must send XK_Tab (0xff09)
    QTest::newRow("Backtab sent as Tab") << QList<KeyInput>{
        {QEvent::KeyPress, Qt::Key_Shift, 50, 0xffe1},
        {QEvent::KeyPress, Qt::Key_Backtab, 23, 0xfe20, Qt::ShiftModifier},
        {QEvent::KeyRelease, Qt::Key_Backtab, 23, 0xfe20, Qt::ShiftModifier},
        {QEvent::KeyRelease, Qt::Key_Shift, 50, 0xffe1},
    } << QStringLiteral("sym 0xffe1 down, sym 0xff09 down, sym 0xff09 up, sym 0xffe1 up");

    // Bug #206598: auto-repeat KeyRelease is stripped before sending to the server
    QTest::newRow("auto-repeat release stripped") << QList<KeyInput>{
        {QEvent::KeyPress, Qt::Key_A, 38, 0x61},
        {QEvent::KeyRelease, Qt::Key_A, 38, 0x61, Qt::NoModifier, true},
        {QEvent::KeyPress, Qt::Key_A, 38, 0x61, Qt::NoModifier, true},
        {QEvent::KeyRelease, Qt::Key_A, 38, 0x61},
    } << QStringLiteral("sym 0x61 down, sym 0x61 down, sym 0x61 up");

    // Releasing Shift before 'A' reports keysym 'a' (0x61) on release, but VNC must release 'A' (0x41)
    QTest::newRow("Shift released before key") << QList<KeyInput>{
        {QEvent::KeyPress, Qt::Key_Shift, 50, 0xffe1},
        {QEvent::KeyPress, Qt::Key_A, 38, 0x41, Qt::ShiftModifier},
        {QEvent::KeyRelease, Qt::Key_Shift, 50, 0xffe1},
        {QEvent::KeyRelease, Qt::Key_A, 38, 0x61},
    } << QStringLiteral("sym 0xffe1 down, sym 0x41 down, sym 0xffe1 up, sym 0x41 up");
}

void VncTest::keyboardEvents()
{
    QFETCH(QList<KeyInput>, inputs);
    QFETCH(QString, expected);

    QVERIFY(connectView());
    for (const KeyInput &input : inputs) {
        sendKey(m_view.get(), input);
    }
    QCOMPARE(receivedKeyEvents(), expected);
}

void VncTest::typeText()
{
    QVERIFY(connectView());

    QSignalSpy finished(m_view->connection(), &RemoteConnection::typingFinished);
    // \n delegates to RemoteConnection::typeCharacter (Return), é is Latin-1, € is Unicode, \x01 is skipped
    m_view->connection()->typeText(QStringLiteral("\n\u00e9\u20ac\x01"));
    QVERIFY(QTest::qWaitFor(
        [&finished] {
            return !finished.isEmpty();
        },
        Timeout));
    QCOMPARE(finished.constFirst().constFirst().toInt(), 1);
    QCOMPARE(receivedKeyEvents(), QStringLiteral("sym 0xff0d down, sym 0xff0d up, sym 0xe9 down, sym 0xe9 up, sym 0x10020ac down, sym 0x10020ac up"));
}

void VncTest::qemuExtendedKeys()
{
    FakeVncServer::Options options;
    options.qemuExtendedKeys = true;
    QVERIFY(connectView(options));

    m_view->show();
    QVERIFY(QTest::qWaitForWindowExposed(m_view.get()));
    m_view->activateWindow();
    m_view->setFocus();

    // Physical regular key: XKB 38 = evdev 30 = XT 0x1e
    sendKey(m_view.get(), {QEvent::KeyPress, Qt::Key_A, 38, 0x61, Qt::NoModifier, false, true});
    sendKey(m_view.get(), {QEvent::KeyRelease, Qt::Key_A, 38, 0x61, Qt::NoModifier, false, true});
    // Physical E0-extended key: Right arrow, XKB 114 = evdev 0x6a -> XT 0x14d -> QEMU 0x80 | 0x4d = 0xcd
    sendKey(m_view.get(), {QEvent::KeyPress, Qt::Key_Right, 114, 0xff53, Qt::NoModifier, false, true});
    sendKey(m_view.get(), {QEvent::KeyRelease, Qt::Key_Right, 114, 0xff53, Qt::NoModifier, false, true});
    // Synthetic key combination sends keycode 0, falling back to plain RFB key events
    m_view->connection()->sendKeyCombination(QKeyCombination(Qt::Key_Delete));

    QCOMPARE(receivedKeyEvents(),
             QStringLiteral("ext 0x61 0x1e down, ext 0x61 0x1e up, ext 0xff53 0xcd down, ext 0xff53 0xcd up, sym 0xffff down, sym 0xffff up"));
}

// Regression of 3b16e039: exact scaled remote pixels must not round down, and fractional positions must floor
void VncTest::scaledPointerMapping()
{
    QVERIFY(connectView());

    // Factor 110/100 = 1.1: 33 / 1.1 is 29.999999999999996 in IEEE 754 (exact pixel 30); 2 / 1.1 is 1.818... (pixel 1)
    m_view->enableScaling(true);
    m_view->scaleResize(110, 110);

    sendMouseMove(m_view.get(), QPointF(33, 2));
    QVERIFY(flushPointerEvents());
    QCOMPARE(m_server->pointerEvents, (QList<FakeVncServer::PointerEvent>{{0, 30, 1}}));
}

void VncTest::wheelScrolling()
{
    QVERIFY(connectView());

    const QPointF pos(10, 20);
    // Partial deltas accumulate across events (+60 + 60 = 1 up tick)
    sendWheel(m_view.get(), pos, QPoint(0, 60));
    sendWheel(m_view.get(), pos, QPoint(0, 60));
    // Reversing direction resets the remainder (+60 then -60 = 0 ticks with -60 remainder, then -60 = 1 down tick)
    sendWheel(m_view.get(), pos, QPoint(0, 60));
    sendWheel(m_view.get(), pos, QPoint(0, -60));
    sendWheel(m_view.get(), pos, QPoint(0, -60));
    // Horizontal wheel ticks
    sendWheel(m_view.get(), pos, QPoint(120, 0));
    sendWheel(m_view.get(), pos, QPoint(-120, 0));

    // Host scroll_multiplier repeats each tick after live configuration update
    m_view->connection()->hostSettings()->configGroup().writeEntry("scroll_multiplier", 3);
    m_view->updateConfiguration();
    sendWheel(m_view.get(), pos, QPoint(0, 120));

    QVERIFY(flushPointerEvents());

    const QList<FakeVncServer::PointerEvent> expected = {
        {0x08, 10, 20},
        {0x00, 10, 20},
        {0x10, 10, 20},
        {0x00, 10, 20},
        {0x20, 10, 20},
        {0x00, 10, 20},
        {0x40, 10, 20},
        {0x00, 10, 20},
        {0x08, 10, 20},
        {0x00, 10, 20},
        {0x08, 10, 20},
        {0x00, 10, 20},
        {0x08, 10, 20},
        {0x00, 10, 20},
    };
    QCOMPARE(m_server->pointerEvents, expected);
}

void VncTest::clipboardPasswordHint_data()
{
    QTest::addColumn<bool>("dontCopyPasswords");
    QTest::addColumn<QStringList>("expectedCutTexts");

    QTest::newRow("blocked when dont_copy_passwords is enabled") << true << QStringList{QStringLiteral("plain")};
    QTest::newRow("sent when dont_copy_passwords is disabled") << false << QStringList{QStringLiteral("secret"), QStringLiteral("plain")};
}

void VncTest::clipboardPasswordHint()
{
    QFETCH(bool, dontCopyPasswords);
    QFETCH(QStringList, expectedCutTexts);

    QVERIFY(connectView({}, [dontCopyPasswords](KConfigGroup &group) {
        group.writeEntry("dont_copy_passwords", dontCopyPasswords);
    }));

    auto *secretData = new QMimeData;
    secretData->setText(QStringLiteral("secret"));
    secretData->setData(QStringLiteral("x-kde-passwordManagerHint"), QByteArrayLiteral("secret"));
    QApplication::clipboard()->setMimeData(secretData);

    // Follow with plain text on the same ordered TCP stream so waiting for it proves whether the secret was sent
    auto *plainData = new QMimeData;
    plainData->setText(QStringLiteral("plain"));
    QApplication::clipboard()->setMimeData(plainData);

    QVERIFY(QTest::qWaitFor(
        [this] {
            return m_server->cutTexts.contains(QStringLiteral("plain"));
        },
        Timeout));
    QCOMPARE(m_server->cutTexts, expectedCutTexts);
}

void VncTest::serverClipboard()
{
    QVERIFY(connectView());

    QApplication::clipboard()->clear();
    // Non-ASCII text catches UTF-8 vs Latin-1 decoding and the stripped trailing NUL in cuttext()
    const QString expected = QStringLiteral("caf\u00e9 \u20ac");
    m_server->sendServerCutText(expected);

    QVERIFY(QTest::qWaitFor(
        [&expected] {
            return QApplication::clipboard()->text() == expected;
        },
        Timeout));
}

void VncTest::colorDepthAndQuality_data()
{
    QTest::addColumn<int>("quality");
    QTest::addColumn<int>("colorDepth");
    QTest::addColumn<QByteArray>("desktopName");
    QTest::addColumn<int>("expectedBpp");
    QTest::addColumn<bool>("expectedTight");

    QTest::newRow("Low preset resolves Auto to 8-bit without Tight") << QualityLow << ColorDepthAuto << QByteArrayLiteral("FakeVNC") << 8 << false;
    QTest::newRow("LowColor8 disables Tight even on Medium preset") << QualityMedium << ColorDepthLowColor8 << QByteArrayLiteral("FakeVNC") << 8 << false;
    QTest::newRow("Intel AMT KVM forces 8-bit over TrueColor") << QualityMedium << ColorDepthTrueColor24 << QByteArrayLiteral("Intel(r) AMT KVM") << 8 << false;
    QTest::newRow("Medium preset negotiates 32-bit Tight") << QualityMedium << ColorDepthAuto << QByteArrayLiteral("FakeVNC") << 32 << true;
}

void VncTest::colorDepthAndQuality()
{
    QFETCH(int, quality);
    QFETCH(int, colorDepth);
    QFETCH(QByteArray, desktopName);
    QFETCH(int, expectedBpp);
    QFETCH(bool, expectedTight);

    FakeVncServer::Options options;
    options.desktopName = desktopName;
    QVERIFY(connectView(options, [quality, colorDepth](KConfigGroup &group) {
        group.writeEntry("quality", quality);
        group.writeEntry("colorDepth", colorDepth);
    }));

    const FakeVncServer::EncodingState state = m_server->encodingState();
    QCOMPARE(state.bitsPerPixel, expectedBpp);
    QCOMPARE(state.preferredEncoding == rfbEncodingTight, expectedTight);
    // QEMU's cursor shapes are broken in other formats (bug 497215)
    QCOMPARE(state.cursorShapes, expectedBpp == 32);
}

void VncTest::liveQualityUpdate()
{
    QVERIFY(connectView({}, [](KConfigGroup &group) {
        group.writeEntry("quality", QualityMedium);
        group.writeEntry("colorDepth", ColorDepthTrueColor24);
    }));

    const int encodingsBefore = m_server->setEncodingsCount();
    KConfigGroup group = m_view->connection()->hostSettings()->configGroup();
    group.writeEntry("quality", QualityCustom);
    group.writeEntry("compressLevel", 2);
    group.writeEntry("enableJpeg", false);
    group.writeEntry("jpegQuality", 4);
    m_view->updateConfiguration();

    QVERIFY(QTest::qWaitFor(
        [this, encodingsBefore] {
            return m_server->setEncodingsCount() > encodingsBefore;
        },
        Timeout));
    QCOMPARE(m_server->connectionCount(), 1);
    const FakeVncServer::EncodingState updated = m_server->encodingState();
    QCOMPARE(updated.bitsPerPixel, 32);
    QCOMPARE(updated.preferredEncoding, rfbEncodingTight);
    QCOMPARE(updated.compressLevel, 2);
    QCOMPARE(updated.jpegQualityLevel, -1);
}

// The server draws its own cursor into the picture, so the local one must not be hidden
void VncTest::viewOnlyKeepsCursorVisible()
{
    m_server = std::make_unique<FakeVncServer>(FakeVncServer::Options{});
    const QUrl url(QStringLiteral("vnc://127.0.0.1:%1").arg(m_server->serverPort()));
    m_view.reset(m_factory->createView(m_factory->createConnection(url, m_config.group(QStringLiteral("host"))), nullptr));
    m_view->showLocalCursor(RemoteView::CursorOff);
    m_view->connection()->setViewOnly(true);

    QVERIFY(m_view->connection()->start());
    QTRY_COMPARE_WITH_TIMEOUT(m_view->connection()->status(), RemoteConnection::Connected, Timeout);
    QCOMPARE(m_view->cursor().shape(), Qt::ArrowCursor);
}

// Bugs 497215 and 442356
void VncTest::remoteCursor()
{
    QVERIFY(connectView());
    const auto cursorIs = [this](Qt::CursorShape shape) {
        const auto served = [this, shape] {
            return m_server->encodingState().cursorShapes == (shape == Qt::BitmapCursor);
        };
        return QTest::qWaitFor(served, Timeout) && waitForCursor(shape);
    };

    // QEMU never draws the cursor itself, so the local one takes the shape it sends
    QVERIFY(cursorIs(Qt::BitmapCursor));

    // The server draws its cursor next to the local one
    m_view->showLocalCursor(RemoteView::CursorOn);
    QVERIFY(cursorIs(Qt::ArrowCursor));
    m_view->showLocalCursor(RemoteView::CursorOff);
    QVERIFY(cursorIs(Qt::BitmapCursor));

    m_view->connection()->setViewOnly(true);
    QVERIFY(cursorIs(Qt::ArrowCursor));
    m_view->connection()->setViewOnly(false);
    QVERIFY(cursorIs(Qt::BitmapCursor));
    QCOMPARE(m_server->connectionCount(), 1);
}

void VncTest::remoteCursorScalesWithView()
{
    QVERIFY(connectView());
    m_view->show();
    QVERIFY(QTest::qWaitForWindowExposed(m_view.get()));
    QVERIFY(waitForCursor(Qt::BitmapCursor));
    const QSizeF size = m_view->cursor().pixmap().deviceIndependentSize();

    m_view->enableScaling(true);
    m_view->scaleResize(300, 300); // from 100x100
    QCOMPARE(m_view->cursor().pixmap().deviceIndependentSize(), size * 3);
}

void VncTest::cursorMovedAtServer()
{
    QVERIFY(connectView());
    // The framebuffer is black, and so is all but the cursor
    const auto paintedCursor = [this] {
        const QImage image = m_view->grab().toImage();
        QRect painted;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                if (qGray(image.pixel(x, y)) > 0) {
                    painted |= QRect(x, y, 1, 1);
                }
            }
        }
        return painted;
    };

    m_server->moveCursor(QPoint(50, 60));
    QTRY_VERIFY_WITH_TIMEOUT(paintedCursor().intersects(QRect(48, 58, 5, 5)), Timeout);
    QCOMPARE(m_view->cursor().shape(), Qt::BlankCursor); // or there would be two

    // The remote cursor follows the local one again
    sendMouseMove(m_view.get(), QPointF(10, 10));
    QCOMPARE(m_view->cursor().shape(), Qt::BitmapCursor);
    QCOMPARE(paintedCursor(), QRect());
}

#if SUPPORT_DESKTOP_RESIZE
void VncTest::resizeDesktop()
{
    QVERIFY(connectView());
    const auto framebufferIs = [this](const QSize &size) {
        return QTest::qWaitFor(
            [this, size] {
                return m_view->connection()->framebufferSize() == size;
            },
            Timeout);
    };

    m_window = std::make_unique<QScrollArea>();
    m_window->setFrameStyle(QFrame::NoFrame);
    m_window->setWidget(m_view.get());
    m_window->resize(120, 110);
    m_window->show();

    // Off by default: the desktop may be shared
    m_view->updateConfiguration();
    QVERIFY(flushPointerEvents());
    QCOMPARE(m_server->desktopSizeRequests, QStringList());

    // Nor for a host saved with a scaling choice before the setting existed
    Settings::setVncResizeDesktop(true);
    KConfigGroup group = m_view->connection()->hostSettings()->configGroup();
    group.writeEntry("windowedScale", false);
    m_view->updateConfiguration();
    QVERIFY(flushPointerEvents());
    QCOMPARE(m_server->desktopSizeRequests, QStringList());

    // Zooming, which saves the scaling choice, keeps following the default
    group.deleteEntry("windowedScale");
    m_view->connection()->hostSettings()->setWindowedScale(false);
    m_window->resize(300, 205);
    m_view->scaleResize(300, 205);
    QVERIFY(framebufferIs(QSize(300, 200)));

    // Not repeated for the size that the server picked instead. updateConfiguration() requests without the timer.
    m_view->updateConfiguration();

    m_window->resize(400, 240);
    m_view->connection()->setViewOnly(true);
    m_window->resize(200, 160);
    m_view->connection()->setViewOnly(false);
    QVERIFY(framebufferIs(QSize(200, 160)));

    m_window->resize(320, 240);
    m_view->scaleResize(320, 240);
    QVERIFY(framebufferIs(QSize(320, 240)));

    // A tab in the background gets its size when it is shown
    m_window->hide();
    m_window->resize(260, 160);
    m_view->updateConfiguration();
    m_window->resize(280, 160);
    m_window->show();
    QVERIFY(framebufferIs(QSize(280, 160)));

    const QStringList expected = {
        QStringLiteral("300x205: 1+0+0 300x205"),
        QStringLiteral("200x160: 1+0+0 200x160"),
        QStringLiteral("320x240: 1+0+0 320x240"),
        QStringLiteral("280x160: 1+0+0 280x160"),
    };
    QCOMPARE(m_server->desktopSizeRequests, expected);
}
#endif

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
    VncTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "vnctest.moc"
