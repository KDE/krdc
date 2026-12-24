/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "../newconnectionpage.h"
#include "../bookmarkstore.h"
#include "../remotedesktopsmodel.h"
#include "settings.h"

#include <QHeaderView>
#include <QLineEdit>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTreeView>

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
    void unknownProtocolIsRefused();
    void editAddress_data();
    void editAddress();
    void enterPassword_data();
    void enterPassword();
    void changedProtocolsKeepSelection();
    void removedProtocolFallsBackToDefault();
    void leftKeyInListGoesToGroup();
    void keepsSortColumnOfOldVersions();
    void clickOnBookmarkIconRemovesBookmark();

private:
    void enter(const QString &text);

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
    m_page->setProtocols({u"vnc"_s, u"rdp"_s, u"spice"_s});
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
    // Saved settings, history and passwords are found by the encoded address
    QTest::newRow("user name with +") << u"alice+admin@megan"_s << u"vnc://alice%2Badmin@megan"_s;
    QTest::newRow("user name with @ and IPv6") << u"alice@example.org@[fe80::1]:5901"_s << u"vnc://alice%40example.org@[fe80::1]:5901"_s;
}

void NewConnectionPageTest::enterAddress()
{
    QFETCH(QString, text);
    QFETCH(QString, expectedUrl);

    enter(text);

    QCOMPARE(m_page->address().toString(QUrl::FullyEncoded), expectedUrl);
}

void NewConnectionPageTest::unknownProtocolIsRefused()
{
    enter(u"ssh://alice@megan"_s);

    QVERIFY2(!m_page->address().isValid(), qPrintable(m_page->address().toString()));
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

void NewConnectionPageTest::enterPassword_data()
{
    QTest::addColumn<QString>("text");
    QTest::addColumn<QString>("expectedUserName");
    QTest::addColumn<QString>("expectedPassword");

    QTest::newRow("with @ and :") << u"alice@example.org:p@ss:word@megan"_s << u"alice@example.org"_s << u"p@ss:word"_s;
    QTest::newRow("escaped @ and :") << u"alice%3Abob:p%40ss@megan"_s << u"alice:bob"_s << u"p@ss"_s;
    QTest::newRow("with %") << u"alice:50%off@megan"_s << u"alice"_s << u"50%off"_s;
    QTest::newRow("empty") << u"alice:@megan"_s << u"alice"_s << QString();
    QTest::newRow("without user name") << u":secret@megan"_s << QString() << u"secret"_s;
}

void NewConnectionPageTest::enterPassword()
{
    QFETCH(QString, text);
    QFETCH(QString, expectedUserName);
    QFETCH(QString, expectedPassword);

    enter(text);

    const QUrl url = m_page->address();
    QCOMPARE(url.host(), u"megan"_s);
    QCOMPARE(url.userName(), expectedUserName);
    QCOMPARE(url.password(), expectedPassword);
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

void NewConnectionPageTest::leftKeyInListGoesToGroup()
{
    m_store->add(QUrl(u"vnc://megan"_s), u"megan"_s);
    Settings::setConnectionListCollapsedGroups({});
    init(); // a new page starts with the bookmark

    auto *list = m_page->findChild<QTreeView *>();
    QVERIFY(list);
    const QModelIndex group = list->model()->index(0, 0);
    list->setCurrentIndex(list->model()->index(0, 0, group));
    QCOMPARE(list->currentIndex().parent(), group);

    QTest::keyClick(list, Qt::Key_Left);
    QCOMPARE(list->currentIndex(), group);
    QVERIFY(list->isExpanded(group));
}

void NewConnectionPageTest::keepsSortColumnOfOldVersions()
{
    Settings::setConnectionListSortColumn(1); // the name, after the bookmark
    init();

    auto *list = m_page->findChild<QTreeView *>();
    QVERIFY(list);
    QCOMPARE(list->header()->sortIndicatorSection(), int(RemoteDesktopsModel::Title));
}

void NewConnectionPageTest::clickOnBookmarkIconRemovesBookmark()
{
    const QString url = u"vnc://megan"_s;
    m_store->add(QUrl(url), u"megan"_s);
    QVERIFY(!m_store->find(url).isNull());
    Settings::setConnectionListCollapsedGroups({});
    init();
    m_page->show();
    QVERIFY(QTest::qWaitForWindowExposed(m_page.get()));

    auto *list = m_page->findChild<QTreeView *>();
    QVERIFY(list);
    const QModelIndex bookmark = list->model()->index(0, RemoteDesktopsModel::Bookmark, list->model()->index(0, 0));
    QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualRect(bookmark).center());
    QVERIFY(m_store->find(url).isNull());
}

QTEST_MAIN(NewConnectionPageTest)

#include "newconnectionpagetest.moc"
