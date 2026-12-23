/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "../newconnectionpage.h"
#include "../bookmarkstore.h"
#include "../remotedesktopsmodel.h"
#include "settings.h"

#include <QLineEdit>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace Qt::StringLiterals;

class NewConnectionPageTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void init();
    void enterAddress_data();
    void enterAddress();
    void unknownProtocolIsRefused_data();
    void unknownProtocolIsRefused();
    void editAddress_data();
    void editAddress();
    void changedProtocolsKeepSelection();
    void removedProtocolFallsBackToDefault();

private:
    void enter(const QString &text);

    const QStringList m_protocols{u"vnc"_s, u"rdp"_s, u"spice"_s};
    QTemporaryDir m_dir;
    std::unique_ptr<BookmarkStore> m_store;
    std::unique_ptr<RemoteDesktopsModel> m_model;
    std::unique_ptr<NewConnectionPage> m_page;
};

void NewConnectionPageTest::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
    QVERIFY(m_dir.isValid());
    Settings::setDefaultProtocol(u"spice"_s);
    m_store = std::make_unique<BookmarkStore>(m_dir.filePath(u"bookmarks.xml"_s));
    m_model = std::make_unique<RemoteDesktopsModel>(nullptr, m_store.get());
}

void NewConnectionPageTest::init()
{
    m_page = std::make_unique<NewConnectionPage>(m_model.get(), m_store.get());
    m_page->setProtocols(m_protocols);
    m_page->setProtocol(u"vnc"_s);
}

void NewConnectionPageTest::enter(const QString &text)
{
    auto *addressInput = m_page->findChild<QLineEdit *>();
    QVERIFY(addressInput);
    addressInput->setText(text);
}

void NewConnectionPageTest::enterAddress_data()
{
    QTest::addColumn<QString>("text");
    QTest::addColumn<QString>("expectedUrl");

    QTest::newRow("host named like a protocol") << u"rdp:5901"_s << u"vnc://rdp:5901"_s;
    QTest::newRow("protocol in capitals") << u"RDP://megan"_s << u"rdp://megan"_s;
    QTest::newRow("spaces around pasted address") << u" rdp://megan "_s << u"rdp://megan"_s;

    QTest::newRow("user name with @") << u"alice@example.org@megan"_s << u"vnc://alice%40example.org@megan"_s;
    QTest::newRow("user name with escaped @") << u"rdp://alice%40example.org@megan"_s << u"rdp://alice%40example.org@megan"_s;
    QTest::newRow("user name with %") << u"50%alice@megan"_s << u"vnc://50%25alice@megan"_s;
    QTest::newRow("user name with #") << u"alice#EXT#@example.org@megan"_s << u"vnc://alice%23EXT%23%40example.org@megan"_s;
    QTest::newRow("user name with @ and IPv6") << u"alice@example.org@[fe80::1]:5901"_s << u"vnc://alice%40example.org@[fe80::1]:5901"_s;
}

void NewConnectionPageTest::enterAddress()
{
    QFETCH(QString, text);
    QFETCH(QString, expectedUrl);

    enter(text);

    QCOMPARE(m_page->address().toString(QUrl::FullyEncoded), expectedUrl);
}

void NewConnectionPageTest::unknownProtocolIsRefused_data()
{
    QTest::addColumn<QString>("text");

    QTest::newRow("host") << u"ssh://megan"_s;
    QTest::newRow("user name and host") << u"ssh://alice@megan"_s;
}

void NewConnectionPageTest::unknownProtocolIsRefused()
{
    QFETCH(QString, text);

    enter(text);

    // KRDC doesn't connect to an address with a path
    const QUrl url = m_page->address();
    QEXPECT_FAIL("user name and host", "The protocol becomes part of the user name", Continue);
    QVERIFY2(!url.isValid() || !m_protocols.contains(url.scheme()) || !url.path().isEmpty(), qPrintable(url.toString()));
}

void NewConnectionPageTest::editAddress_data()
{
    QTest::addColumn<QString>("url");
    QTest::addColumn<QString>("expectedUrl");

    QTest::newRow("password is left out") << u"rdp://alice:secret@megan:3390"_s << u"rdp://alice@megan:3390"_s;
    QTest::newRow("user name with @") << u"rdp://alice%40example.org@megan"_s << u"rdp://alice%40example.org@megan"_s;
    QTest::newRow("IPv6 and port") << u"rdp://[fe80::1]:3390"_s << u"rdp://[fe80::1]:3390"_s;
    QTest::newRow("domain from an RDP file") << u"rdp://alice@megan?domain=CORP"_s << u"rdp://alice@megan?domain=CORP"_s;
}

void NewConnectionPageTest::editAddress()
{
    QFETCH(QString, url);
    QFETCH(QString, expectedUrl);

    m_page->setAddress(QUrl(url));

    QVERIFY2(!m_page->addressText().contains(u"secret"_s), qPrintable(m_page->addressText()));
    QCOMPARE(m_page->address().toString(QUrl::FullyEncoded), expectedUrl);
}

void NewConnectionPageTest::changedProtocolsKeepSelection()
{
    enter(u"megan"_s);
    m_page->setProtocol(u"rdp"_s);

    m_page->setProtocols({u"rdp"_s, u"spice"_s});

    QCOMPARE(m_page->address().scheme(), u"rdp"_s);
}

void NewConnectionPageTest::removedProtocolFallsBackToDefault()
{
    enter(u"megan"_s);
    m_page->setProtocol(u"rdp"_s);

    m_page->setProtocols({u"vnc"_s, u"spice"_s});

    QCOMPARE(m_page->address().scheme(), u"spice"_s);
}

QTEST_MAIN(NewConnectionPageTest)

#include "newconnectionpagetest.moc"
