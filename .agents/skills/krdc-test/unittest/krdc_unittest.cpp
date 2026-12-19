// Starting point for logic tests: a RemoteView with no protocol behind it.
// Replace the test slots with the behaviour under test.
#include "hostpreferences.h"
#include "remoteview.h"

#include <KSharedConfig>
#include <QKeyEvent>
#include <QSignalSpy>
#include <QTest>

class FakePreferences : public HostPreferences
{
    Q_OBJECT
public:
    explicit FakePreferences(QObject *parent)
        // In-memory config: nothing is read from or written to disk.
        : HostPreferences(KSharedConfig::openConfig(QString(), KConfig::SimpleConfig)->group(QStringLiteral("fake://host")), parent)
    {
    }

protected:
    QWidget *createProtocolSpecificConfigPage(QWidget *) override
    {
        return nullptr;
    }
};

class FakeView : public RemoteView
{
    Q_OBJECT
public:
    QList<int> keys; // Qt::Key of every press forwarded to the "remote"

    using RemoteView::setStatus;

    HostPreferences *hostPreferences() override
    {
        return &m_preferences;
    }

private:
    FakePreferences m_preferences{this};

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
