/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "../sessionactions.h"
#include "../connectiontab.h"
#include "fakeconnection.h"
#include "remoteview.h"

#include <KActionCollection>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>
#include <QTimer>

// A connected session that records the text typed into it.
class TestConnection : public FakeConnection
{
    Q_OBJECT

public:
    bool supportsScaling() const override
    {
        return true;
    }

    QString typed;

protected:
    bool typeCharacter(char32_t character) override
    {
        if (!FakeConnection::typeCharacter(character)) {
            return false;
        }
        typed += QChar::fromUcs4(character);
        return true;
    }
};

class TestView : public RemoteView
{
    Q_OBJECT

public:
    using RemoteView::RemoteView;

    qreal currentZoom() const override
    {
        return scaling() ? scaledZoom : zoomFactor();
    }

    qreal scaledZoom = 1.0; // the zoom that Fit to Window results in
};

// A tab with its view, which the tab owns
struct Session {
    TestConnection *connection = new TestConnection;
    TestView *view = new TestView(connection);
    ConnectionTab tab{view, QUrl(QStringLiteral("test://host")), {}, nullptr};
};

class SessionActionsTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void zoomChoiceReplacesFitting_data();
    void zoomChoiceReplacesFitting();
    void fullScreenKeepsWindowedFit();
    void zoomStepsFromFittedZoom_data();
    void zoomStepsFromFittedZoom();
    void zoomStepsEnd_data();
    void zoomStepsEnd();
    void actionsFollowTab();
    void typeCopiedLine();
    void reportsSkippedCharacters_data();
    void reportsSkippedCharacters();

private:
    KActionCollection m_collection{this};
    SessionActions m_actions{&m_collection, nullptr};
};

void SessionActionsTest::zoomChoiceReplacesFitting_data()
{
    QTest::addColumn<QString>("fitting");
    QTest::addColumn<QString>("choice");
    QTest::addColumn<bool>("expectedScale");
    QTest::addColumn<HostSettings::Fit>("expectedFit");

    QTest::newRow("window to width") << QStringLiteral("scale") << QStringLiteral("fit_width") << false << HostSettings::Fit::Width;
    QTest::newRow("width to window") << QStringLiteral("fit_width") << QStringLiteral("scale") << true << HostSettings::Fit::None;
    QTest::newRow("window to actual size") << QStringLiteral("scale") << QStringLiteral("zoom_original") << false << HostSettings::Fit::None;
    QTest::newRow("height to actual size") << QStringLiteral("fit_height") << QStringLiteral("zoom_original") << false << HostSettings::Fit::None;
}

void SessionActionsTest::zoomChoiceReplacesFitting()
{
    QFETCH(QString, fitting);
    QFETCH(QString, choice);
    QFETCH(bool, expectedScale);
    QFETCH(HostSettings::Fit, expectedFit);

    Session session;
    m_actions.setTab(&session.tab);
    m_collection.action(fitting)->trigger();
    m_collection.action(choice)->trigger();

    QCOMPARE(session.view->scaling(), expectedScale);
    QCOMPARE(session.tab.fit(), expectedFit);
    // for the next connection
    QCOMPARE(session.connection->hostSettings()->windowedScale(), expectedScale);
    QCOMPARE(session.connection->hostSettings()->windowedFit(), expectedFit);
}

void SessionActionsTest::fullScreenKeepsWindowedFit()
{
    Session session;
    m_actions.setTab(&session.tab);
    m_collection.action(QStringLiteral("fit_width"))->trigger();
    session.tab.setWindowState(Qt::WindowFullScreen);
    m_collection.action(QStringLiteral("scale"))->trigger();

    const HostSettings *settings = session.connection->hostSettings();
    QCOMPARE(settings->windowedFit(), HostSettings::Fit::Width);
    QCOMPARE(settings->windowedScale(), false);
    QCOMPARE(settings->fullscreenScale(), true);
}

void SessionActionsTest::zoomStepsFromFittedZoom_data()
{
    QTest::addColumn<qreal>("fittedZoom");
    QTest::addColumn<QString>("action");
    QTest::addColumn<qreal>("expectedZoom");

    QTest::newRow("in between levels") << 1.3 << QStringLiteral("zoom_in") << 1.5;
    QTest::newRow("out between levels") << 1.3 << QStringLiteral("zoom_out") << 1.25;
    // Already shown as 150% and 125%, so going there would seem to do nothing
    QTest::newRow("in just below a level") << 1.498 << QStringLiteral("zoom_in") << 1.75;
    QTest::newRow("out just above a level") << 1.252 << QStringLiteral("zoom_out") << 1.1;
}

void SessionActionsTest::zoomStepsFromFittedZoom()
{
    QFETCH(qreal, fittedZoom);
    QFETCH(QString, action);
    QFETCH(qreal, expectedZoom);

    Session session;
    session.view->scaledZoom = fittedZoom;
    m_actions.setTab(&session.tab);
    m_collection.action(QStringLiteral("scale"))->trigger();
    m_collection.action(action)->trigger();

    QCOMPARE(session.view->currentZoom(), expectedZoom);
}

void SessionActionsTest::zoomStepsEnd_data()
{
    QTest::addColumn<qreal>("zoom");
    QTest::addColumn<QString>("action");
    QTest::addColumn<QString>("opposite");

    QTest::newRow("largest") << 3.0 << QStringLiteral("zoom_in") << QStringLiteral("zoom_out");
    QTest::newRow("smallest") << 0.33 << QStringLiteral("zoom_out") << QStringLiteral("zoom_in");
}

void SessionActionsTest::zoomStepsEnd()
{
    QFETCH(qreal, zoom);
    QFETCH(QString, action);
    QFETCH(QString, opposite);

    Session session;
    session.view->setZoomFactor(zoom);
    m_actions.setTab(&session.tab);
    QVERIFY(m_collection.action(action)->isEnabled());
    m_collection.action(action)->trigger();

    QVERIFY(!m_collection.action(action)->isEnabled());
    QVERIFY(m_collection.action(opposite)->isEnabled());
}

void SessionActionsTest::actionsFollowTab()
{
    const QAction *fitToWindow = m_collection.action(QStringLiteral("scale"));
    const QAction *sendCtrlAltDel = m_collection.action(QStringLiteral("send_ctrl_alt_del"));
    QAction *viewOnly = m_collection.action(QStringLiteral("view_only"));

    Session watched;
    watched.connection->setViewOnly(true);
    watched.view->enableScaling(true);
    m_actions.setTab(&watched.tab);
    QVERIFY(fitToWindow->isChecked());
    QVERIFY(viewOnly->isChecked());
    QVERIFY(!sendCtrlAltDel->isEnabled());

    Session controlled;
    m_actions.setTab(&controlled.tab);
    QVERIFY(!fitToWindow->isChecked());
    QVERIFY(!viewOnly->isChecked());
    QVERIFY(sendCtrlAltDel->isEnabled());

    viewOnly->trigger();
    QVERIFY(controlled.connection->viewOnly());
    QVERIFY(!sendCtrlAltDel->isEnabled());

    // The New Connection page
    m_actions.setTab(nullptr);
    QVERIFY(!viewOnly->isEnabled());
    QVERIFY(!viewOnly->isChecked());
}

// The line break would press Enter in the remote desktop
void SessionActionsTest::typeCopiedLine()
{
    QGuiApplication::clipboard()->setText(QStringLiteral("ls -l\r\n\r\n"));

    Session session;
    m_actions.setTab(&session.tab);
    QSignalSpy finished(session.connection, &RemoteConnection::typingFinished);
    // Leftover line breaks would make it ask first, so cancel that to fail instead of waiting for an answer
    QTimer cancelDialog;
    connect(&cancelDialog, &QTimer::timeout, this, []() {
        if (QWidget *dialog = QApplication::activeModalWidget()) {
            dialog->close();
        }
    });
    cancelDialog.start();
    m_collection.action(QStringLiteral("type_clipboard"))->trigger();

    QVERIFY(finished.wait());
    QCOMPARE(session.connection->typed, QStringLiteral("ls -l"));
}

void SessionActionsTest::reportsSkippedCharacters_data()
{
    QTest::addColumn<bool>("switchTab");
    QTest::addColumn<int>("expectedMessages");

    QTest::newRow("current tab") << false << 1;
    QTest::newRow("another tab by now") << true << 0;
}

void SessionActionsTest::reportsSkippedCharacters()
{
    QFETCH(bool, switchTab);
    QFETCH(int, expectedMessages);

    // The US keyboard has no key for the second one
    QGuiApplication::clipboard()->setText(QStringLiteral("a\u0161"));

    Session session;
    Session other;
    m_actions.setTab(&session.tab);
    QSignalSpy finished(session.connection, &RemoteConnection::typingFinished);
    const QSignalSpy messages(&m_actions, &SessionActions::messageRequested);
    m_collection.action(QStringLiteral("type_clipboard"))->trigger();
    if (switchTab) {
        m_actions.setTab(&other.tab);
    }

    QVERIFY(finished.wait());
    QCOMPARE(messages.count(), expectedMessages);
}

int main(int argc, char *argv[])
{
    // Isolate from the desktop session, including its clipboard
    qputenv("DBUS_SESSION_BUS_ADDRESS", "disabled:");
    qunsetenv("XDG_CURRENT_DESKTOP");
    qunsetenv("QT_QPA_PLATFORMTHEME");
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QStandardPaths::setTestModeEnabled(true);

    QApplication app(argc, argv);
    SessionActionsTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "sessionactionstest.moc"
