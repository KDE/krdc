/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "../connectiontab.h"
#include "../connectionstatuswidget.h"
#include "remoteview.h"

#include <KConfig>
#include <KConfigGroup>

#include <QApplication>
#include <QLabel>
#include <QPushButton>
#include <QScrollBar>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>

using namespace Qt::StringLiterals;

static constexpr auto SetupMessage = "Message during setup"_L1;
static constexpr auto Reason = "Reason of the server"_L1;

static ConnectionError error(QLatin1StringView title, ConnectionError::Stage stage = ConnectionError::Stage::Network)
{
    ConnectionError error = ConnectionError::create(stage);
    error.title = title;
    return error;
}

// An error that the connection may survive
static ConnectionError message(QLatin1StringView title)
{
    ConnectionError message = error(title);
    message.fatal = false;
    return message;
}

// A view whose connection the test moves on
class TestView : public RemoteView
{
    Q_OBJECT

public:
    using RemoteView::reportError;
    using RemoteView::setCanceledByUser;
    using RemoteView::setStatus;

    HostSettings *hostSettings() override
    {
        return &m_settings;
    }
    void disconnectFromHost()
    {
        Q_EMIT disconnected();
        setStatus(Disconnected);
    }

protected:
    bool startConnection() override
    {
        setStatus(Connecting);
        return true;
    }
    void startQuittingConnection() override
    {
    }
    void handleKeyEvent(QKeyEvent *) override
    {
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

private:
    KConfig m_config{QString(), KConfig::SimpleConfig}; // in memory
    HostSettings m_settings{m_config.group(u"host"_s)};
};

class ConnectionTabTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init();
    void cleanup();
    void firstFatalErrorIsShown();
    void explainDisconnect_data();
    void explainDisconnect();
    void requestedDisconnectClosesTab();
    void reconnect_data();
    void reconnect();
    void focusFollowsContent();
    void lostConnectionMovesFocus_data();
    void lostConnectionMovesFocus();
    void errorHasNoScrollBars();

private:
    bool shows(QLatin1StringView text) const;

    std::unique_ptr<ConnectionTab> m_tab;
    TestView *m_view = nullptr; // owned by the tab
};

void ConnectionTabTest::init()
{
    m_view = new TestView;
    m_tab = std::make_unique<ConnectionTab>(m_view, QUrl(u"test://127.0.0.1"_s), RemoteViewFactory::ConnectionFile(), nullptr);
    QVERIFY(m_view->start());
}

void ConnectionTabTest::cleanup()
{
    m_tab.reset();
}

bool ConnectionTabTest::shows(QLatin1StringView text) const
{
    const auto labels = m_tab->findChildren<QLabel *>();
    return std::any_of(labels.cbegin(), labels.cend(), [this, text](const QLabel *label) {
        return label->text() == text && label->isVisibleTo(m_tab.get());
    });
}

void ConnectionTabTest::firstFatalErrorIsShown()
{
    const QSignalSpy closeRequests(m_tab.get(), &ConnectionTab::closeRequested);
    const QSignalSpy viewDeleted(m_view, &QObject::destroyed);

    m_view->reportError(error(Reason));
    m_view->reportError(error("Teardown"_L1));
    m_view->disconnectFromHost();

    QTRY_COMPARE(viewDeleted.size(), 1);
    QVERIFY(!m_tab->view());
    QVERIFY(shows(Reason));
    QVERIFY(!shows("Teardown"_L1));
    QCOMPARE(closeRequests.size(), 0);
}

void ConnectionTabTest::explainDisconnect_data()
{
    QTest::addColumn<bool>("setupMessage");
    QTest::addColumn<bool>("connected");
    QTest::addColumn<bool>("lateReason");
    QTest::addColumn<QStringList>("expectedTexts"); // of the backend; without one KRDC explains it
    QTest::addColumn<bool>("expectedSessionEnded");

    QTest::newRow("during setup") << false << false << false << QStringList() << false;
    QTest::newRow("reason follows") << false << true << true << QStringList{Reason} << true;
    QTest::newRow("message during setup") << true << false << false << QStringList{SetupMessage} << false;
    QTest::newRow("connected after message") << true << true << false << QStringList() << true;
}

void ConnectionTabTest::explainDisconnect()
{
    QFETCH(const bool, setupMessage);
    QFETCH(const bool, connected);
    QFETCH(const bool, lateReason);
    QFETCH(const QStringList, expectedTexts);
    QFETCH(const bool, expectedSessionEnded);

    QSignalSpy ended(m_tab.get(), &ConnectionTab::connectionEnded);
    if (setupMessage) {
        m_view->reportError(message(SetupMessage));
    }
    if (connected) {
        m_view->setStatus(RemoteView::Connected);
    }
    m_view->disconnectFromHost();
    if (lateReason) {
        m_view->reportError(error(Reason, ConnectionError::Stage::ConnectionLost));
    }

    QVERIFY(ended.wait());
    QStringList texts;
    for (const auto text : {SetupMessage, Reason}) {
        if (shows(text)) {
            texts << text;
        }
    }
    QCOMPARE(texts, expectedTexts);
    QVERIFY(m_tab->statusWidget()->isVisibleTo(m_tab.get()));
    QCOMPARE(m_tab->statusWidget()->sessionDisconnected(), expectedSessionEnded);
}

void ConnectionTabTest::requestedDisconnectClosesTab()
{
    QSignalSpy closeRequests(m_tab.get(), &ConnectionTab::closeRequested);

    m_view->setCanceledByUser();
    m_view->disconnectFromHost();

    QVERIFY(closeRequests.wait());
    QVERIFY(!m_tab->statusWidget()->hasError());
}

void ConnectionTabTest::reconnect_data()
{
    QTest::addColumn<int>("previousAttempt");
    QTest::addColumn<bool>("connected");
    QTest::addColumn<bool>("automatic");
    QTest::addColumn<bool>("expectedPrompt");
    QTest::addColumn<int>("expectedAttempt");

    QTest::newRow("user, could not connect") << 0 << false << false << true << 0;
    QTest::newRow("user, connection lost") << 0 << true << false << false << 0;
    QTest::newRow("automatic, still down") << 2 << false << true << false << 3;
}

void ConnectionTabTest::reconnect()
{
    QFETCH(const int, previousAttempt);
    QFETCH(const bool, connected);
    QFETCH(const bool, automatic);
    QFETCH(const bool, expectedPrompt);
    QFETCH(const int, expectedAttempt);

    const QSignalSpy requests(m_tab.get(), &ConnectionTab::reconnectRequested);
    m_tab->statusWidget()->setReconnectAttempt(previousAttempt);
    if (connected) {
        m_view->setStatus(RemoteView::Connected);
    }
    ConnectionError lost = error(Reason, connected ? ConnectionError::Stage::ConnectionLost : ConnectionError::Stage::Network);
    lost.transient = true;
    m_view->reportError(lost);
    m_tab->statusWidget()->setAutoReconnect(automatic);

    // Reconnects right away, also during the countdown of an automatic attempt
    const auto buttons = m_tab->findChildren<QPushButton *>();
    const auto reconnectButton = std::find_if(buttons.cbegin(), buttons.cend(), [this](const QPushButton *button) {
        return button->isDefault() && button->isVisibleTo(m_tab.get());
    });
    QVERIFY(reconnectButton != buttons.cend());
    (*reconnectButton)->click();

    QCOMPARE(requests.size(), 1);
    QCOMPARE(requests.at(0), QVariantList({expectedPrompt, expectedAttempt}));
}

void ConnectionTabTest::focusFollowsContent()
{
    m_tab->show();
    QVERIFY(QTest::qWaitForWindowActive(m_tab.get()));
    m_tab->focusContent(Qt::OtherFocusReason);
    QVERIFY(m_tab->statusWidget()->isAncestorOf(m_tab->focusWidget()));

    m_view->setStatus(RemoteView::Connected);
    QCOMPARE(m_tab->focusWidget(), m_view);
}

void ConnectionTabTest::lostConnectionMovesFocus_data()
{
    QTest::addColumn<QString>("focus");
    QTest::addColumn<bool>("expectedMove");

    QTest::newRow("remote desktop") << u"view"_s << true;
    QTest::newRow("tab, after the host key") << u"tab"_s << true;
    QTest::newRow("outside the tab") << u"toolbar"_s << false;
}

void ConnectionTabTest::lostConnectionMovesFocus()
{
    QFETCH(const QString, focus);
    QFETCH(const bool, expectedMove);

    QWidget window;
    auto *layout = new QVBoxLayout(&window);
    auto *toolbar = new QPushButton(&window);
    ConnectionTab *tab = m_tab.release();
    layout->addWidget(toolbar);
    layout->addWidget(tab);
    m_view->setStatus(RemoteView::Connected);
    toolbar->setObjectName("toolbar"_L1);
    tab->setObjectName("tab"_L1);
    m_view->setObjectName("view"_L1);
    window.show();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    window.findChild<QWidget *>(focus)->setFocus();
    QCOMPARE(QApplication::focusWidget()->objectName(), focus);

    // At once, as VNC does
    m_view->reportError(error(Reason, ConnectionError::Stage::ConnectionLost));
    m_view->disconnectFromHost();

    QTRY_VERIFY(tab->statusWidget()->focusProxy()->isVisible());
    QCOMPARE(QApplication::focusWidget(), expectedMove ? tab->statusWidget()->focusProxy() : toolbar);
}

// Those of a remote desktop that is larger than the tab
void ConnectionTabTest::errorHasNoScrollBars()
{
    m_tab->resize(400, 300);
    m_view->resize(800, 600);
    m_tab->show();
    m_view->setStatus(RemoteView::Connected);
    QTRY_VERIFY(m_tab->horizontalScrollBar()->isVisible() && m_tab->verticalScrollBar()->isVisible());

    m_view->reportError(error(Reason));
    QTRY_VERIFY(!m_tab->horizontalScrollBar()->isVisible() && !m_tab->verticalScrollBar()->isVisible());
}

int main(int argc, char *argv[])
{
    qputenv("DBUS_SESSION_BUS_ADDRESS", "disabled:");
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QStandardPaths::setTestModeEnabled(true);

    QApplication app(argc, argv);
    ConnectionTabTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "connectiontabtest.moc"
