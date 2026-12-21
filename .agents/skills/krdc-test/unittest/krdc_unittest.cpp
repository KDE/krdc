// Starting point for logic tests: a RemoteView with no protocol behind it.
// Replace the test slots with the behaviour under test.
#include "hostsettings.h"
#include "remoteview.h"

#include <KSharedConfig>
#include <QKeyEvent>
#include <QSignalSpy>
#include <QTest>

class FakeView : public RemoteView
{
    Q_OBJECT
public:
    QList<int> keys; // Qt::Key of every press forwarded to the "remote"

    using RemoteView::setStatus;

    HostSettings *hostSettings() override
    {
        return &m_settings;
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

class KrdcUnitTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void connectsAndForwardsKeys()
    {
        FakeView view;
        QSignalSpy status(&view, &RemoteView::statusChanged);
        QVERIFY(view.start());
        QCOMPARE(view.status(), RemoteView::Connected);
        QVERIFY(!status.isEmpty());

        view.resize(320, 240);
        view.show();
        view.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&view));
        view.setFocus();
        QTest::keyClick(&view, Qt::Key_A);
        QCOMPARE(view.keys, QList<int>{Qt::Key_A});
    }
};

QTEST_MAIN(KrdcUnitTest)
#include "krdc_unittest.moc"
