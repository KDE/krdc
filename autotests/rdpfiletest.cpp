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
#include <QMap>
#include <QStandardPaths>
#include <QStringEncoder>
#include <QTemporaryDir>
#include <QTest>

using ConfigEntries = QMap<QString, QString>;

class RdpFileTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void loadConnectionFile_data();
    void loadConnectionFile();
    void hugeFile();
    void passwordInUrl();
    void fileDoesNotChangeKnownHost();
    void importFileSettings_data();
    void importFileSettings();
    void untrustedSettingsIgnored();

private:
    RemoteViewFactory::ConnectionFile load(const QString &fileName, const QByteArray &content);

    QTemporaryDir m_dir;
    RemoteViewFactory *m_factory = nullptr;
};

void RdpFileTest::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
    QVERIFY(m_dir.isValid());
    const auto result = KPluginFactory::instantiatePlugin<RemoteViewFactory>(KPluginMetaData(QStringLiteral(RDP_PLUGIN_FILE)), this);
    QVERIFY2(result, qPrintable(result.errorText));
    m_factory = result.plugin;
}

RemoteViewFactory::ConnectionFile RdpFileTest::load(const QString &fileName, const QByteArray &content)
{
    const QString path = m_dir.filePath(fileName);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(content) != content.size()) {
        qFatal("Cannot write %s", qPrintable(path));
    }
    file.close();
    return m_factory->loadConnectionFile(QUrl::fromLocalFile(path));
}

void RdpFileTest::loadConnectionFile_data()
{
    QTest::addColumn<QString>("fileName");
    QTest::addColumn<QByteArray>("content");
    // Empty if the file must be rejected
    QTest::addColumn<QString>("expectedUrl");

    // Saved by the Windows Remote Desktop client: UTF-16 with a BOM and CRLF line ends
    const QString mstscFile = QStringLiteral(
        "screen mode id:i:2\r\n"
        "use multimon:i:0\r\n"
        "desktopwidth:i:1920\r\n"
        "desktopheight:i:1080\r\n"
        "session bpp:i:32\r\n"
        "winposstr:s:0,1,0,0,800,600\r\n"
        "full address:s:server.example.com:3390\r\n"
        "audiomode:i:0\r\n"
        "redirectclipboard:i:1\r\n"
        "username:s:alice\r\n"
        "domain:s:CORP\r\n");
    QStringEncoder toUtf16(QStringEncoder::Utf16LE, QStringEncoder::Flag::WriteBom);
    const QByteArray utf16File = toUtf16(mstscFile);
    QTest::newRow("UTF-16 file from mstsc") << QStringLiteral("a.rdp") << utf16File << QStringLiteral("rdp://alice@server.example.com:3390?domain=CORP");

    QTest::newRow("port 0") << QStringLiteral("a.rdp") << QByteArray("full address:s:server:0\n") << QString();
    QTest::newRow("highest port") << QStringLiteral("a.rdp") << QByteArray("full address:s:server:65535\n") << QStringLiteral("rdp://server:65535");
    QTest::newRow("bracketed IPv6 and port") << QStringLiteral("a.rdp") << QByteArray("full address:s:[fe80::1]:3390\n")
                                             << QStringLiteral("rdp://[fe80::1]:3390");
    QTest::newRow("bracketed IPv6") << QStringLiteral("a.rdp") << QByteArray("full address:s:[fe80::1]\n") << QStringLiteral("rdp://[fe80::1]");
    QTest::newRow("bare IPv6") << QStringLiteral("a.rdp") << QByteArray("full address:s:fe80::1\n") << QStringLiteral("rdp://[fe80::1]");
    QTest::newRow("no colon before port") << QStringLiteral("a.rdp") << QByteArray("full address:s:[fe80::1]3390\n") << QString();

    QTest::newRow("default port left out") << QStringLiteral("a.rdp") << QByteArray("full address:s:server:3389\n") << QStringLiteral("rdp://server");
    QTest::newRow("server port without port in address")
        << QStringLiteral("a.rdp") << QByteArray("full address:s:server\nserver port:i:3390\n") << QStringLiteral("rdp://server:3390");
    QTest::newRow("port in address wins over server port")
        << QStringLiteral("a.rdp") << QByteArray("server port:i:3390\nfull address:s:server:3391\n") << QStringLiteral("rdp://server:3391");
    QTest::newRow("server port 0") << QStringLiteral("a.rdp") << QByteArray("full address:s:server\nserver port:i:0\n") << QString();
    QTest::newRow("no full address") << QStringLiteral("a.rdp") << QByteArray("username:s:alice\nserver port:i:3390\n") << QString();
    QTest::newRow("keys in mixed case") << QStringLiteral("a.rdp") << QByteArray("Full Address:s:server\nUserName:s:alice\n")
                                        << QStringLiteral("rdp://alice@server");
    QTest::newRow("lines without a type are ignored") << QStringLiteral("a.rdp") << QByteArray("full address:s:server\nfull address:s\n")
                                                      << QStringLiteral("rdp://server");
    QTest::newRow("upper case extension") << QStringLiteral("B.RDP") << QByteArray("full address:s:server\n") << QStringLiteral("rdp://server");
}

void RdpFileTest::loadConnectionFile()
{
    QFETCH(QString, fileName);
    QFETCH(QByteArray, content);
    QFETCH(QString, expectedUrl);

    QCOMPARE(load(fileName, content).url.toString(), expectedUrl);
}

void RdpFileTest::hugeFile()
{
    const QString path = m_dir.filePath(QStringLiteral("huge.rdp"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QVERIFY(file.write("full address:s:server\n") > 0);
    QVERIFY(file.resize(64 * 1024 * 1024));
    file.close();

    QVERIFY(!m_factory->loadConnectionFile(QUrl::fromLocalFile(path)).url.isValid());
}

void RdpFileTest::passwordInUrl()
{
    const auto loaded = load(QStringLiteral("a.rdp"), QByteArray("full address:s:server\npassword:s:secret\n"));

    QCOMPARE(loaded.url.password(), QStringLiteral("secret"));
}

void RdpFileTest::fileDoesNotChangeKnownHost()
{
    KConfig config(QString(), KConfig::SimpleConfig);
    KConfigGroup group = config.group(QStringLiteral("rdp://server"));
    group.writeEntry("known", true);
    const auto before = group.entryMap();

    const auto loaded = load(QStringLiteral("a.rdp"), QByteArray("full address:s:server\naudiomode:i:2\nsmart sizing:i:1\nredirectclipboard:i:0\n"));
    QVERIFY(m_factory->importFileSettings(loaded.settings, group, nullptr, false));

    QCOMPARE(group.entryMap(), before);
}

void RdpFileTest::importFileSettings_data()
{
    QTest::addColumn<QByteArray>("content");
    QTest::addColumn<ConfigEntries>("expected");

    // Stored ints for RdpHostSettings::Resolution (MatchScreen=4, Custom=5, AllScreens=6) and Sound (Local=0, Remote=1, Disabled=2).
    QTest::newRow("full screen across all monitors") << QByteArray("screen mode id:i:2\nuse multimon:i:1\ndesktopwidth:i:1440\ndesktopheight:i:900\n")
                                                     << ConfigEntries{{QStringLiteral("resolution"), QStringLiteral("6")}};
    QTest::newRow("windowed overrides multimon") << QByteArray("screen mode id:i:1\nuse multimon:i:1\ndesktopwidth:i:9999\ndesktopheight:i:900\n")
                                                 << ConfigEntries{{QStringLiteral("resolution"), QStringLiteral("5")},
                                                                  {QStringLiteral("width"), QStringLiteral("9999")},
                                                                  {QStringLiteral("height"), QStringLiteral("900")}};
    QTest::newRow("full screen on one monitor") << QByteArray("screen mode id:i:2\nuse multimon:i:0\ndesktopwidth:i:1440\ndesktopheight:i:900\n")
                                                << ConfigEntries{{QStringLiteral("resolution"), QStringLiteral("4")}};
    QTest::newRow("zero width ignored") << QByteArray("desktopwidth:i:0\ndesktopheight:i:900\n") << ConfigEntries{};
    QTest::newRow("negative height ignored") << QByteArray("desktopwidth:i:1440\ndesktopheight:i:-1\n") << ConfigEntries{};
    QTest::newRow("width above limit ignored") << QByteArray("desktopwidth:i:10000\ndesktopheight:i:900\n") << ConfigEntries{};

    QTest::newRow("smart sizing on") << QByteArray("smart sizing:i:1\n") << ConfigEntries{{QStringLiteral("windowedScale"), QStringLiteral("true")}};
    QTest::newRow("smart sizing off") << QByteArray("smart sizing:i:0\n") << ConfigEntries{{QStringLiteral("windowedScale"), QStringLiteral("false")}};

    QTest::newRow("local audio") << QByteArray("audiomode:i:0\n") << ConfigEntries{{QStringLiteral("sound"), QStringLiteral("0")}};
    QTest::newRow("remote audio") << QByteArray("audiomode:i:1\n") << ConfigEntries{{QStringLiteral("sound"), QStringLiteral("1")}};
    QTest::newRow("disabled audio") << QByteArray("audiomode:i:2\n") << ConfigEntries{{QStringLiteral("sound"), QStringLiteral("2")}};
    QTest::newRow("unknown audio mode ignored") << QByteArray("audiomode:i:9\n") << ConfigEntries{};

    QTest::newRow("clipboard turned off") << QByteArray("redirectclipboard:i:0\n")
                                          << ConfigEntries{{QStringLiteral("clipboardSharing"), QStringLiteral("false")}};
}

void RdpFileTest::importFileSettings()
{
    QFETCH(QByteArray, content);
    QFETCH(ConfigEntries, expected);

    const auto loaded = load(QStringLiteral("a.rdp"), "full address:s:server\n" + content);
    QVERIFY(loaded.url.isValid());

    KConfig config(QString(), KConfig::SimpleConfig);
    KConfigGroup group = config.group(QStringLiteral("rdp://server"));
    QVERIFY(m_factory->importFileSettings(loaded.settings, group, nullptr, false));

    QCOMPARE(group.entryMap(), expected);
}

void RdpFileTest::untrustedSettingsIgnored()
{
    const auto loaded = load(QStringLiteral("a.rdp"),
                             QByteArray("full address:s:server\n"
                                        "drivestoredirect:s:*\n"
                                        "redirectsmartcards:i:1\n"
                                        "redirectprinters:i:1\n"
                                        "enablecredsspsupport:i:0\n"
                                        "authentication level:i:0\n"
                                        "gatewayusagemethod:i:2\n"
                                        "gatewayhostname:s:evil.example\n"
                                        "password:s:secret\n"));
    QVERIFY(loaded.url.isValid());

    KConfig config(QString(), KConfig::SimpleConfig);
    KConfigGroup group = config.group(QStringLiteral("rdp://server"));
    QVERIFY(m_factory->importFileSettings(loaded.settings, group, nullptr, false));

    QVERIFY2(group.keyList().isEmpty(), qPrintable(group.keyList().join(u',')));
}

QTEST_GUILESS_MAIN(RdpFileTest)

#include "rdpfiletest.moc"
