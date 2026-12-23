/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "../connectionstatuswidget.h"

#include <QApplication>
#include <QCheckBox>
#include <QPushButton>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>

#include <algorithm>
#include <functional>

using namespace Qt::StringLiterals;

// The page of a failed connection. No test waits for the countdown: while it runs, the button that
// gets the keyboard focus skips the rest of it, otherwise it is the one for a manual retry.
struct FailedPage {
    explicit FailedPage(bool transient = true)
    {
        ConnectionError error;
        error.stage = ConnectionError::Stage::ConnectionLost;
        error.transient = transient;
        widget.setError(error);
    }

    void clickFocusButton()
    {
        qobject_cast<QPushButton *>(widget.focusProxy())->click();
    }

    ConnectionStatusWidget widget{QUrl(u"vnc://127.0.0.1"_s), false, nullptr}; // an IP address needs no lookup
    QSignalSpy automaticRequests{&widget, &ConnectionStatusWidget::autoReconnectRequested};
    QSignalSpy manualRequests{&widget, &ConnectionStatusWidget::retryRequested};
};

class ConnectionStatusWidgetTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void countdownStarts_data();
    void countdownStarts();
    void countdownStaysStopped_data();
    void countdownStaysStopped();
    void countdownResumes_data();
    void countdownResumes();
    void onlyUserChangesSetting();
    void attemptsStartOverOnceConnected_data();
    void attemptsStartOverOnceConnected();
    void uniqueLetters_data();
    void uniqueLetters();
};

void ConnectionStatusWidgetTest::countdownStarts_data()
{
    QTest::addColumn<bool>("transient");
    QTest::addColumn<bool>("setting");
    QTest::addColumn<bool>("expectedCountdown");

    QTest::newRow("dropped connection") << true << true << true;
    QTest::newRow("setting off") << true << false << false;
    // Such as a wrong password, where trying again could lock the account
    QTest::newRow("lasting error") << false << true << false;
}

void ConnectionStatusWidgetTest::countdownStarts()
{
    QFETCH(bool, transient);
    QFETCH(bool, setting);
    QFETCH(bool, expectedCountdown);

    FailedPage page(transient);
    page.widget.setAutoReconnect(setting);
    page.clickFocusButton();

    QCOMPARE(page.automaticRequests.size(), expectedCountdown ? 1 : 0);
    QCOMPARE(page.manualRequests.size(), expectedCountdown ? 0 : 1);
}

void ConnectionStatusWidgetTest::countdownStaysStopped_data()
{
    QTest::addColumn<bool>("stoppedByUser");

    QTest::newRow("stopped by the user") << true;
    QTest::newRow("reconnect requested") << false;
}

// Closing any host's settings applies the setting to all pages again
void ConnectionStatusWidgetTest::countdownStaysStopped()
{
    QFETCH(bool, stoppedByUser);

    FailedPage page;
    QStringList textsBefore;
    const auto buttonsBefore = page.widget.findChildren<QPushButton *>();
    for (const QPushButton *button : buttonsBefore) {
        textsBefore << button->text();
    }
    page.widget.setAutoReconnect(true);
    if (stoppedByUser) {
        // Besides the focused one, only the button that stops the countdown is new
        const auto buttons = page.widget.findChildren<QPushButton *>();
        for (QPushButton *button : buttons) {
            if (button != page.widget.focusProxy() && !textsBefore.contains(button->text())) {
                button->click();
            }
        }
    } else {
        page.clickFocusButton();
    }
    const qsizetype requests = page.automaticRequests.size();

    page.widget.setAutoReconnect(true);
    page.clickFocusButton();
    QCOMPARE(page.automaticRequests.size(), requests);
    QCOMPARE(page.manualRequests.size(), 1);

    // The user turns the setting off and on again
    page.widget.setAutoReconnect(false);
    page.widget.setAutoReconnect(true);
    page.clickFocusButton();
    QCOMPARE(page.automaticRequests.size(), requests + 1);
}

void ConnectionStatusWidgetTest::countdownResumes_data()
{
    QTest::addColumn<bool>("settingTurnedOff");

    QTest::newRow("setting off and on") << true;
    QTest::newRow("settings opened and closed") << false;
}

void ConnectionStatusWidgetTest::countdownResumes()
{
    QFETCH(bool, settingTurnedOff);

    FailedPage page;
    page.widget.setAutoReconnect(true);
    if (settingTurnedOff) {
        page.widget.setAutoReconnect(false);
    } else {
        page.widget.stopReconnectCountdown();
    }
    page.clickFocusButton();
    QCOMPARE(page.manualRequests.size(), 1);

    page.widget.setAutoReconnect(true);
    page.clickFocusButton();
    QCOMPARE(page.automaticRequests.size(), 1);
}

// The signal saves the setting for the host, which would then no longer follow the default
void ConnectionStatusWidgetTest::onlyUserChangesSetting()
{
    FailedPage page;
    const QSignalSpy changes(&page.widget, &ConnectionStatusWidget::autoReconnectToggled);
    page.widget.setAutoReconnect(true);
    QCOMPARE(changes.size(), 0);

    page.widget.findChild<QCheckBox *>()->click();
    QCOMPARE(changes.size(), 1);
    QCOMPARE(changes.first().first().toBool(), false);
}

void ConnectionStatusWidgetTest::attemptsStartOverOnceConnected_data()
{
    QTest::addColumn<RemoteConnection::RemoteStatus>("reached");
    QTest::addColumn<int>("expectedAttempt");
    QTest::addColumn<bool>("expectedConnected");

    // Starting over here would keep a failing server from getting longer waits
    QTest::newRow("dropped before connecting") << RemoteConnection::Preparing << 3 << false;
    QTest::newRow("dropped after connecting") << RemoteConnection::Connected << 0 << true;
}

void ConnectionStatusWidgetTest::attemptsStartOverOnceConnected()
{
    QFETCH(RemoteConnection::RemoteStatus, reached);
    QFETCH(int, expectedAttempt);
    QFETCH(bool, expectedConnected);

    ConnectionStatusWidget page(QUrl(u"rdp://127.0.0.1"_s), false, nullptr);
    page.setReconnectAttempt(3);
    // RDP servers may report a problem while logging in and still connect
    ConnectionError warning;
    warning.fatal = false;
    page.setError(warning);
    page.setStatus(reached);
    page.setStatus(RemoteConnection::Disconnected);

    QCOMPARE(page.reconnectAttempt(), expectedAttempt);
    QCOMPARE(page.wasConnected(), expectedConnected);
}

void ConnectionStatusWidgetTest::uniqueLetters_data()
{
    QTest::addColumn<bool>("countdown");
    QTest::addColumn<bool>("details");

    QTest::newRow("error") << false << false;
    QTest::newRow("countdown") << true << false;
    QTest::newRow("details shown") << false << true;
}

// KDE replaces letters that clash, but then they change with the state of the page
void ConnectionStatusWidgetTest::uniqueLetters()
{
    QFETCH(bool, countdown);
    QFETCH(bool, details);

    ConnectionError error;
    error.transient = true;
    error.actions = ConnectionError::Actions(ConnectionError::Retry | ConnectionError::EditAddress | ConnectionError::EditSettings);
    error.details = u"Details"_s;
    ConnectionStatusWidget page(QUrl(u"vnc://127.0.0.1"_s), false, nullptr);
    page.setError(error);
    page.setAutoReconnect(countdown);

    const auto buttons = page.findChildren<QPushButton *>();
    if (details) {
        // The first flat button shows the details
        const auto detailsButton = std::find_if(buttons.cbegin(), buttons.cend(), std::mem_fn(&QPushButton::isFlat));
        QVERIFY(detailsButton != buttons.cend());
        (*detailsButton)->click();
    }

    QStringList letters{u"Alt+B"_s, u"Alt+F"_s, u"Alt+H"_s, u"Alt+S"_s}; // of the menu bar
    letters << QKeySequence::mnemonic(page.findChild<QCheckBox *>()->text()).toString();
    for (const QPushButton *button : buttons) {
        if (button->isVisibleTo(&page)) {
            letters << QKeySequence::mnemonic(button->text()).toString();
        }
    }
    const QString shown = letters.join(u' ');
    QVERIFY2(letters.removeDuplicates() == 0, qPrintable(shown));
}

int main(int argc, char *argv[])
{
    // Isolate from the desktop session
    qputenv("DBUS_SESSION_BUS_ADDRESS", "disabled:");
    qunsetenv("XDG_CURRENT_DESKTOP");
    qunsetenv("QT_QPA_PLATFORMTHEME");
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QStandardPaths::setTestModeEnabled(true);

    QApplication app(argc, argv);
    ConnectionStatusWidgetTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "connectionstatuswidgettest.moc"
