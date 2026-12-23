/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "remoteviewfactory.h"

#include <KConfig>
#include <KConfigGroup>
#include <KPluginFactory>
#include <KPluginMetaData>

#include <QFile>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

class SpiceFileTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void loadConnectionFile_data();
    void loadConnectionFile();
    void hugeFile();
    void reopenSavedFileUrlWithoutFile();
    void importFileSettings();

private:
    RemoteViewFactory::ConnectionFile load(const QString &fileName, const QByteArray &content);

    QTemporaryDir m_dir;
    RemoteViewFactory *m_factory = nullptr;
};

void SpiceFileTest::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
    QVERIFY(m_dir.isValid());
    const auto result = KPluginFactory::instantiatePlugin<RemoteViewFactory>(KPluginMetaData(QStringLiteral(SPICE_PLUGIN_FILE)), this);
    QVERIFY2(result, qPrintable(result.errorText));
    m_factory = result.plugin;
}

RemoteViewFactory::ConnectionFile SpiceFileTest::load(const QString &fileName, const QByteArray &content)
{
    const QString path = m_dir.filePath(fileName);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(content) != content.size()) {
        qFatal("Cannot write %s", qPrintable(path));
    }
    file.close();
    return m_factory->loadConnectionFile(QUrl::fromLocalFile(path));
}

void SpiceFileTest::loadConnectionFile_data()
{
    QTest::addColumn<QString>("fileName");
    QTest::addColumn<QByteArray>("content");
    // Empty if the file must be rejected
    QTest::addColumn<QString>("expectedUrl");

    const QByteArray ovirtFile =
        "[virt-viewer]\n"
        "type=spice\n"
        "title=VM 100 (web & db)\n"
        "host=kvm.example.com\n"
        "port=-1\n"
        "tls-port=5901\n"
        "password=one-time-ticket\n"
        "host-subject=O=Example,CN=kvm.example.com\n"
        "ca=-----BEGIN CERTIFICATE-----\\nMIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8A\\n-----END CERTIFICATE-----\\n\n"
        "proxy=http://proxy.example.com:3128\n"
        "delete-this-file=1\n";
    QTest::newRow("oVirt file") << QStringLiteral("console.vv") << ovirtFile << QStringLiteral("spice://kvm.example.com?vv=VM%20100%20%28web%20%26%20db%29");

    QTest::newRow("plain port without tls-port") << QStringLiteral("a.vv")
                                                 << QByteArray("[virt-viewer]\ntype=spice\nhost=server.example.com\nport=5900\ntitle=desktop\n")
                                                 << QStringLiteral("spice://server.example.com?vv=desktop");
    QTest::newRow("highest port") << QStringLiteral("a.vv") << QByteArray("[virt-viewer]\ntype=spice\nhost=server.example.com\nport=65535\ntitle=desktop\n")
                                  << QStringLiteral("spice://server.example.com?vv=desktop");
    QTest::newRow("both ports missing") << QStringLiteral("a.vv") << QByteArray("[virt-viewer]\ntype=spice\nhost=server.example.com\n") << QString();
    QTest::newRow("port 0") << QStringLiteral("a.vv") << QByteArray("[virt-viewer]\ntype=spice\nhost=server.example.com\nport=0\n") << QString();
    QTest::newRow("port above 65535") << QStringLiteral("a.vv") << QByteArray("[virt-viewer]\ntype=spice\nhost=server.example.com\nport=65536\ntls-port=5901\n")
                                      << QString();
    QTest::newRow("non-numeric tls-port") << QStringLiteral("a.vv")
                                          << QByteArray("[virt-viewer]\ntype=spice\nhost=server.example.com\nport=5900\ntls-port=abc\n") << QString();

    QTest::newRow("proxy without scheme") << QStringLiteral(
        "a.vv") << QByteArray("[virt-viewer]\ntype=spice\nhost=server.example.com\ntls-port=5901\nproxy=proxy.example.com:3128\ntitle=vm\n")
                                          << QStringLiteral("spice://server.example.com?vv=vm");
    QTest::newRow("https proxy") << QStringLiteral(
        "a.vv") << QByteArray("[virt-viewer]\ntype=spice\nhost=server.example.com\ntls-port=5901\nproxy=https://proxy.example.com:3128\ntitle=vm\n")
                                 << QStringLiteral("spice://server.example.com?vv=vm");
    QTest::newRow("unsupported proxy scheme") << QStringLiteral(
        "a.vv") << QByteArray("[virt-viewer]\ntype=spice\nhost=server.example.com\ntls-port=5901\nproxy=socks5://proxy.example.com:1080\n")
                                              << QString();
    QTest::newRow("proxy with empty host") << QStringLiteral("a.vv")
                                           << QByteArray("[virt-viewer]\ntype=spice\nhost=server.example.com\ntls-port=5901\nproxy=http:///path\n")
                                           << QString();

    // Include a proxy so QUrl::setHost() failing cannot mask a missing host check
    QTest::newRow("empty host") << QStringLiteral("a.vv") << QByteArray("[virt-viewer]\ntype=spice\nhost=\nport=5900\nproxy=http://proxy.example.com:3128\n")
                                << QString();
    QTest::newRow("host with space") << QStringLiteral("a.vv")
                                     << QByteArray("[virt-viewer]\ntype=spice\nhost=server name\nport=5900\nproxy=http://proxy.example.com:3128\n")
                                     << QString();
    QTest::newRow("host with control character") << QStringLiteral("a.vv")
                                                 << QByteArray("[virt-viewer]\ntype=spice\nhost=server\x01\nport=5900\nproxy=http://proxy.example.com:3128\n")
                                                 << QString();

    QTest::newRow("ticket host falls back to proxy host")
        << QStringLiteral("a.vv")
        << QByteArray("[virt-viewer]\ntype=spice\nhost=pvespiceproxy:67e8a1b2::100::node1\ntls-port=61000\nproxy=http://pve.example.com:3128\ntitle=VM 100\n")
        << QStringLiteral("spice://pve.example.com?vv=VM%20100");
    QTest::newRow("ticket host without proxy") << QStringLiteral("a.vv")
                                               << QByteArray("[virt-viewer]\ntype=spice\nhost=pvespiceproxy:67e8a1b2::100::node1\ntls-port=61000\n")
                                               << QString();

    QTest::newRow("missing title uses host") << QStringLiteral("a.vv") << QByteArray("[virt-viewer]\ntype=spice\nhost=server.example.com\ntls-port=5901\n")
                                             << QStringLiteral("spice://server.example.com?vv=server.example.com");

    QTest::newRow("upper case extension") << QStringLiteral("B.VV") << QByteArray("[virt-viewer]\ntype=spice\nhost=server.example.com\nport=5900\ntitle=vm\n")
                                          << QStringLiteral("spice://server.example.com?vv=vm");
    QTest::newRow("non-.vv extension") << QStringLiteral("console.txt")
                                       << QByteArray("[virt-viewer]\ntype=spice\nhost=server.example.com\nport=5900\ntitle=vm\n") << QString();
    QTest::newRow("non-spice type") << QStringLiteral("a.vv") << QByteArray("[virt-viewer]\ntype=vnc\nhost=server.example.com\nport=5900\n") << QString();
}

void SpiceFileTest::loadConnectionFile()
{
    QFETCH(QString, fileName);
    QFETCH(QByteArray, content);
    QFETCH(QString, expectedUrl);

    QCOMPARE(load(fileName, content).url.toString(QUrl::FullyEncoded), expectedUrl);
}

void SpiceFileTest::hugeFile()
{
    const QString path = m_dir.filePath(QStringLiteral("huge.vv"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QVERIFY(file.write("[virt-viewer]\ntype=spice\nhost=server.example.com\nport=5900\n") > 0);
    QVERIFY(file.resize(64 * 1024 * 1024));
    file.close();

    QVERIFY(!m_factory->loadConnectionFile(QUrl::fromLocalFile(path)).url.isValid());
}

void SpiceFileTest::reopenSavedFileUrlWithoutFile()
{
    const auto loaded = load(QStringLiteral("saved.vv"), QByteArray("[virt-viewer]\ntype=spice\nhost=127.0.0.1\nport=5900\ntitle=VM 100\n"));
    QVERIFY(loaded.url.isValid());

    KConfig config(QString(), KConfig::SimpleConfig);
    KConfigGroup group = config.group(loaded.url.toString());
    const std::unique_ptr<RemoteConnection> connection(m_factory->createConnection(loaded.url, group));
    QSignalSpy errors(connection.get(), &RemoteConnection::connectionError);

    QVERIFY(!connection->start());
    QCOMPARE(errors.size(), 1);
    QCOMPARE(errors.at(0).at(0).value<ConnectionError>().stage, ConnectionError::Stage::Session);
    QCOMPARE(connection->status(), RemoteConnection::Disconnected);
}

void SpiceFileTest::importFileSettings()
{
    KConfig config(QString(), KConfig::SimpleConfig);
    KConfigGroup group = config.group(QStringLiteral("spice://pve.example.com"));

    const auto loaded =
        load(QStringLiteral("proxied.vv"),
             QByteArray("[virt-viewer]\ntype=spice\nhost=pvespiceproxy:ticket\nport=-1\ntls-port=61000\nproxy=http://pve.example.com:3128\ntitle=VM 100\n"));
    QVERIFY(loaded.url.isValid());
    QVERIFY(m_factory->importFileSettings(loaded.settings, group, nullptr, true));

    const std::unique_ptr<RemoteConnection> connection(m_factory->createConnection(loaded.url, group));
    QCOMPARE(connection->host(), QStringLiteral("pvespiceproxy:ticket"));
    QCOMPARE(connection->port(), 61000);
}

QTEST_MAIN(SpiceFileTest)

#include "spicefiletest.moc"
