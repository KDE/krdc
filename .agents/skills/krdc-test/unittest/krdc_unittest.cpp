// Starting point for logic tests: a RemoteConnection with no protocol behind it, and its view.
// Replace the test slots with the behaviour under test.
#include "hostsettings.h"
#include "remoteview.h"

#include <KSharedConfig>
#include <QKeyEvent>
#include <QSignalSpy>
#include <QTest>

class FakeConnection : public RemoteConnection
{
    Q_OBJECT
public:
    QList<int> keys; // Qt::Key of every press forwarded to the "remote"

    using RemoteConnection::setStatus;

    HostSettings *hostSettings() override
    {
        return &m_settings;
    }
    void sendWheelEvent(QWheelEvent *) override
    {
    }
    void sendMouseEvent(QMouseEvent *) override
    {
    }

private:
    // In-memory config: nothing is read from or written to disk.
    HostSettings m_settings{KSharedConfig::openConfig(QString(), KConfig::SimpleConfig)->group(QStringLiteral("fake://host"))};

protected:
    bool startConnection() override
    {
        setStatus(Connected);
        return true;
    }
    void startQuittingConnection() override
    {
    }
    void handleKeyEvent(QKeyEvent *event) override
    {
        if (event->type() == QEvent::KeyPress) {
            keys << event->key();
        }
    }
    void handleLocalClipboardChanged(const QMimeData *) override
    {
    }
};

class KrdcUnitTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void connectsAndForwardsKeys()
    {
        auto *connection = new FakeConnection;
        RemoteView view(connection);
        QSignalSpy status(connection, &RemoteConnection::statusChanged);
        QVERIFY(connection->start());
        QCOMPARE(connection->status(), RemoteConnection::Connected);
        QVERIFY(!status.isEmpty());

        view.resize(320, 240);
        view.show();
        view.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&view));
        view.setFocus();
        QTest::keyClick(&view, Qt::Key_A);
        QCOMPARE(connection->keys, QList<int>{Qt::Key_A});
    }
};

QTEST_MAIN(KrdcUnitTest)
#include "krdc_unittest.moc"
