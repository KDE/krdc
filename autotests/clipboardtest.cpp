/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "fakeconnection.h"

#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QImage>
#include <QMimeData>
#include <QPointer>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>
#include <QThread>
#include <QUrl>

#include <memory>

struct ClipboardPayload {
    bool hasText = false;
    QString text;
    bool hasHtml = false;
    QString html;
    bool hasUrls = false;
    QList<QUrl> urls;
    bool hasImage = false;
    QImage image;

    static ClipboardPayload fromText(const QString &value)
    {
        ClipboardPayload p;
        p.hasText = true;
        p.text = value;
        return p;
    }

    static ClipboardPayload fromHtml(const QString &textValue, const QString &htmlValue)
    {
        ClipboardPayload p;
        p.hasText = true;
        p.text = textValue;
        p.hasHtml = true;
        p.html = htmlValue;
        return p;
    }

    static ClipboardPayload fromImage(const QImage &imageValue)
    {
        ClipboardPayload p;
        p.hasImage = true;
        p.image = imageValue;
        return p;
    }
};
Q_DECLARE_METATYPE(ClipboardPayload)

static QMimeData *makeMimeData(const ClipboardPayload &payload)
{
    auto *data = new QMimeData;
    if (payload.hasText) {
        data->setText(payload.text);
    }
    if (payload.hasHtml) {
        data->setHtml(payload.html);
    }
    if (payload.hasUrls) {
        data->setUrls(payload.urls);
    }
    if (payload.hasImage) {
        data->setImageData(payload.image);
    }
    return data;
}

static QMimeData *textMimeData(const QString &text)
{
    auto *data = new QMimeData;
    data->setText(text);
    return data;
}

static QImage solidImage(const QColor &color)
{
    QImage image(2, 2, QImage::Format_ARGB32);
    image.fill(color);
    return image;
}

class ClipboardConnection : public FakeConnection
{
public:
    using FakeConnection::FakeConnection;

    QList<ClipboardPayload> received;

protected:
    void handleLocalClipboardChanged(const QMimeData *data) override
    {
        ClipboardPayload payload;
        payload.hasText = data->hasText();
        if (payload.hasText) {
            payload.text = data->text();
        }
        payload.hasHtml = data->hasHtml();
        if (payload.hasHtml) {
            payload.html = data->html();
        }
        payload.hasUrls = data->hasUrls();
        if (payload.hasUrls) {
            payload.urls = data->urls();
        }
        payload.hasImage = data->hasImage();
        if (payload.hasImage) {
            payload.image = qvariant_cast<QImage>(data->imageData());
        }
        received.append(payload);
    }
};

class ClipboardTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void cleanup();

    void echoLoopSuppression_data();
    void echoLoopSuppression();
    void crossSessionFileUrlsClearInsteadOfRelaying();
    void emptyTextOnlyOfferIgnored();
    void guardsBlockLocalToRemote_data();
    void guardsBlockLocalToRemote();
    void guardsBlockRemoteToLocal_data();
    void guardsBlockRemoteToLocal();
    void crossThreadDeliveryCancelledWhenConnectionDestroyed();
};

void ClipboardTest::cleanup()
{
    QClipboard *clipboard = QApplication::clipboard();
    if (!clipboard->ownsClipboard()) {
        return;
    }
    clipboard->clear(QClipboard::Clipboard);

    // Qt on X11 reports its own clear a second time when the X server's event arrives.
    // Wait for it here, or the next case's connections get it as a local clipboard change.
    QSignalSpy lateChange(clipboard, &QClipboard::dataChanged);
    QVERIFY(lateChange.wait());
}

void ClipboardTest::echoLoopSuppression_data()
{
    QTest::addColumn<ClipboardPayload>("fromA");
    QTest::addColumn<ClipboardPayload>("fromB");
    QTest::addColumn<bool>("expectRelayToA");

    QTest::newRow("CRLF echo of LF text suppressed") << ClipboardPayload::fromText(QStringLiteral("line1\nline2"))
                                                     << ClipboardPayload::fromText(QStringLiteral("line1\r\nline2")) << false;
    QTest::newRow("changed text relayed") << ClipboardPayload::fromText(QStringLiteral("line1\nline2"))
                                          << ClipboardPayload::fromText(QStringLiteral("line1\nline3")) << true;
    QTest::newRow("changed HTML with same text relayed") << ClipboardPayload::fromHtml(QStringLiteral("hello"), QStringLiteral("<b>hello</b>"))
                                                         << ClipboardPayload::fromHtml(QStringLiteral("hello"), QStringLiteral("<i>hello</i>")) << true;
    QTest::newRow("identical image echo suppressed") << ClipboardPayload::fromImage(solidImage(Qt::red)) << ClipboardPayload::fromImage(solidImage(Qt::red))
                                                     << false;
    QTest::newRow("changed image relayed") << ClipboardPayload::fromImage(solidImage(Qt::red)) << ClipboardPayload::fromImage(solidImage(Qt::blue)) << true;
}

void ClipboardTest::echoLoopSuppression()
{
    QFETCH(ClipboardPayload, fromA);
    QFETCH(ClipboardPayload, fromB);
    QFETCH(bool, expectRelayToA);

    ClipboardConnection connectionA;
    ClipboardConnection connectionB;

    connectionA.remoteClipboardChanged(makeMimeData(fromA));
    QCOMPARE(connectionB.received.size(), 1);
    QVERIFY(connectionA.received.isEmpty());
    connectionB.received.clear();

    connectionB.remoteClipboardChanged(makeMimeData(fromB));

    QVERIFY(connectionB.received.isEmpty());
    if (expectRelayToA) {
        QCOMPARE(connectionA.received.size(), 1);
        QCOMPARE(connectionA.received.first().text, fromB.text);
        QCOMPARE(connectionA.received.first().html, fromB.html);
        QCOMPARE(connectionA.received.first().image, fromB.image);
    } else {
        QVERIFY(connectionA.received.isEmpty());
    }
}

void ClipboardTest::crossSessionFileUrlsClearInsteadOfRelaying()
{
    ClipboardConnection connectionA;
    ClipboardConnection connectionB;

    const QList<QUrl> fuseUrls = {QUrl::fromLocalFile(QStringLiteral("/tmp/rdp-fuse/secret.txt"))};
    auto *data = new QMimeData;
    data->setUrls(fuseUrls);
    data->setText(QStringLiteral("/tmp/rdp-fuse/secret.txt"));

    connectionA.remoteClipboardChanged(data);

    // Local clipboard keeps the URLs for local paste, but the other connection gets an empty-text clear.
    const QMimeData *local = QApplication::clipboard()->mimeData(QClipboard::Clipboard);
    QVERIFY(local);
    QCOMPARE(local->urls(), fuseUrls);
    QVERIFY(connectionA.received.isEmpty());
    QCOMPARE(connectionB.received.size(), 1);
    QVERIFY(!connectionB.received.first().hasUrls);
    QVERIFY(connectionB.received.first().urls.isEmpty());
    QVERIFY(connectionB.received.first().hasText);
    QVERIFY(connectionB.received.first().text.isEmpty());
}

void ClipboardTest::emptyTextOnlyOfferIgnored()
{
    ClipboardConnection connectionA;
    ClipboardConnection connectionB;

    connectionA.remoteClipboardChanged(textMimeData(QString()));

    const QMimeData *local = QApplication::clipboard()->mimeData(QClipboard::Clipboard);
    QVERIFY(local && local->hasText() && local->text().isEmpty());
    QVERIFY(connectionB.received.isEmpty());

    // Empty text accompanied by another format (e.g. an image) must still be relayed.
    const QImage image = solidImage(Qt::green);
    ClipboardPayload emptyTextWithImage = ClipboardPayload::fromImage(image);
    emptyTextWithImage.hasText = true;
    connectionA.remoteClipboardChanged(makeMimeData(emptyTextWithImage));
    QCOMPARE(connectionB.received.size(), 1);
    QVERIFY(connectionB.received.first().hasImage);
    QCOMPARE(connectionB.received.first().image, image);
}

void ClipboardTest::guardsBlockLocalToRemote_data()
{
    QTest::addColumn<bool>("viewOnly");
    QTest::addColumn<bool>("clipboardSharing");
    QTest::addColumn<bool>("connected");

    QTest::newRow("view-only") << true << true << true;
    QTest::newRow("clipboard sharing disabled") << false << false << true;
    QTest::newRow("disconnected") << false << true << false;
}

void ClipboardTest::guardsBlockLocalToRemote()
{
    QFETCH(bool, viewOnly);
    QFETCH(bool, clipboardSharing);
    QFETCH(bool, connected);

    ClipboardConnection connectionA;
    ClipboardConnection connectionB(connected ? RemoteConnection::Connected : RemoteConnection::Disconnected);
    connectionB.setViewOnly(viewOnly);
    connectionB.hostSettings()->setClipboardSharing(clipboardSharing);

    connectionA.remoteClipboardChanged(textMimeData(QStringLiteral("from-a")));

    QVERIFY(connectionB.received.isEmpty());
}

void ClipboardTest::guardsBlockRemoteToLocal_data()
{
    QTest::addColumn<bool>("viewOnly");
    QTest::addColumn<bool>("clipboardSharing");

    QTest::newRow("view-only") << true << true;
    QTest::newRow("clipboard sharing disabled") << false << false;
}

void ClipboardTest::guardsBlockRemoteToLocal()
{
    QFETCH(bool, viewOnly);
    QFETCH(bool, clipboardSharing);

    ClipboardConnection connectionA;
    ClipboardConnection connectionB;

    connectionB.remoteClipboardChanged(textMimeData(QStringLiteral("existing")));
    connectionB.received.clear();

    connectionA.setViewOnly(viewOnly);
    connectionA.hostSettings()->setClipboardSharing(clipboardSharing);

    QMimeData *blocked = textMimeData(QStringLiteral("blocked"));
    const QPointer<QMimeData> guard(blocked);
    connectionA.remoteClipboardChanged(blocked);

    QVERIFY(guard.isNull());
    QCOMPARE(QApplication::clipboard()->text(QClipboard::Clipboard), QStringLiteral("existing"));
    QVERIFY(connectionB.received.isEmpty());
}

void ClipboardTest::crossThreadDeliveryCancelledWhenConnectionDestroyed()
{
    auto connectionA = std::make_unique<ClipboardConnection>();
    ClipboardConnection connectionB;

    QMimeData *data = textMimeData(QStringLiteral("after-destroy"));
    const QPointer<QMimeData> guard(data);

    std::unique_ptr<QThread> worker(QThread::create([connection = connectionA.get(), data]() {
        connection->remoteClipboardChanged(data);
    }));
    worker->start();
    QVERIFY(worker->wait(5000));

    // Destroy the connection before the main thread processes the queued delivery.
    connectionA.reset();
    QCoreApplication::processEvents();

    QVERIFY(guard.isNull());
    QVERIFY(QApplication::clipboard()->text(QClipboard::Clipboard).isEmpty());
    QVERIFY(connectionB.received.isEmpty());
}

int main(int argc, char *argv[])
{
    // Isolate from the desktop session bus and Plasma platform theme
    qputenv("DBUS_SESSION_BUS_ADDRESS", "disabled:");
    qunsetenv("XDG_CURRENT_DESKTOP");
    qunsetenv("QT_QPA_PLATFORMTHEME");
    qputenv("QT_QPA_PLATFORM", "xcb");
    QStandardPaths::setTestModeEnabled(true);

    QApplication app(argc, argv);
    ClipboardTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "clipboardtest.moc"
