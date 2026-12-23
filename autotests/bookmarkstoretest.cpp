/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "../bookmarkstore.h"

#include <KBookmarkManager>

#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace Qt::StringLiterals;

class BookmarkStoreTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void init();
    void removeSameUrlTwiceInFolder();
    void removeFromBookmarksKeepsHistory();
    void findPrefersBookmarkOverHistory();
    void reconnectMovesHistoryEntryToTop();
    void historyChangedOutside();
    void historyFolderDeletedOutside();
    void bookmarkConnectionWithoutPassword();
    void bookmarkConnectionOnce();

private:
    // The titles of all entries in document order, those in folders as "folder/title"
    QStringList titles() const;

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<BookmarkStore> m_store;
};

static void appendTitles(const KBookmarkGroup &group, const QString &prefix, QStringList &titles)
{
    for (KBookmark bookmark = group.first(); !bookmark.isNull(); bookmark = group.next(bookmark)) {
        if (bookmark.isGroup()) {
            appendTitles(bookmark.toGroup(), BookmarkStore::isHistoryFolder(bookmark) ? u"history/"_s : bookmark.fullText() + u'/', titles);
        } else {
            titles << prefix + bookmark.fullText();
        }
    }
}

QStringList BookmarkStoreTest::titles() const
{
    QStringList titles;
    appendTitles(m_store->manager()->root(), QString(), titles);
    return titles;
}

void BookmarkStoreTest::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
}

void BookmarkStoreTest::init()
{
    m_store.reset();
    m_dir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_dir->isValid());
    m_store = std::make_unique<BookmarkStore>(m_dir->filePath(u"bookmarks.xml"_s));
}

void BookmarkStoreTest::removeSameUrlTwiceInFolder()
{
    const QUrl url(u"vnc://host"_s);
    const QUrl other(u"vnc://other"_s);
    KBookmarkGroup folder = m_store->manager()->root().createNewFolder(u"folder"_s);
    folder.addBookmark(u"first"_s, url, QString());
    folder.addBookmark(u"second"_s, url, QString());
    folder.addBookmark(u"other"_s, other, QString());
    m_store->add(url, u"third"_s);
    m_store->add(other, u"other"_s);
    m_store->addToHistory(url, u"visited"_s);

    m_store->remove(url.url());

    QCOMPARE(titles(), QStringList({u"folder/other"_s, u"other"_s}));
}

void BookmarkStoreTest::removeFromBookmarksKeepsHistory()
{
    const QUrl url(u"vnc://host"_s);
    m_store->addToHistory(url, u"visited"_s);
    m_store->add(url, u"favorite"_s);

    m_store->removeFromBookmarks(url.url(), u"favorite"_s);

    QCOMPARE(titles(), QStringList({u"history/favorite"_s}));
}

void BookmarkStoreTest::findPrefersBookmarkOverHistory()
{
    const QUrl url(u"vnc://host"_s);
    m_store->addToHistory(url, u"visited"_s);
    QCOMPARE(m_store->find(url.url()).fullText(), u"visited"_s);

    m_store->add(url, u"favorite"_s);
    QCOMPARE(m_store->find(url.url()).fullText(), u"favorite"_s);
}

void BookmarkStoreTest::reconnectMovesHistoryEntryToTop()
{
    // Saved without the password, so it is the same entry on the next visit
    m_store->addToHistory(QUrl(u"vnc://user:secret@host"_s), u"host"_s);
    m_store->addToHistory(QUrl(u"vnc://other"_s), u"other"_s);
    m_store->addToHistory(QUrl(u"vnc://user@host"_s), u"new title"_s);

    QCOMPARE(titles(), QStringList({u"history/host"_s, u"history/other"_s}));
}

void BookmarkStoreTest::historyChangedOutside()
{
    const QUrl url(u"vnc://host"_s);
    m_store->addToHistory(url, u"visited"_s);
    QSignalSpy reloaded(m_store->manager(), &KBookmarkManager::changed);
    KBookmarkManager editor(m_store->manager()->path());
    KBookmarkGroup folder = editor.root().first().toGroup();
    folder.setFullText(u"Recent"_s);
    folder.addBookmark(u"outside"_s, QUrl(u"vnc://outside"_s), QString());
    editor.emitChanged();
    QVERIFY(reloaded.wait());

    m_store->addToHistory(QUrl(u"vnc://new"_s), u"new"_s);
    m_store->renameInHistory(url, u"renamed"_s);

    QCOMPARE(titles(), QStringList({u"history/new"_s, u"history/renamed"_s, u"history/outside"_s}));
}

void BookmarkStoreTest::historyFolderDeletedOutside()
{
    m_store->addToHistory(QUrl(u"vnc://host"_s), u"visited"_s);
    QSignalSpy reloaded(m_store->manager(), &KBookmarkManager::changed);
    KBookmarkManager editor(m_store->manager()->path());
    editor.root().deleteBookmark(editor.root().first());
    editor.emitChanged();
    QVERIFY(reloaded.wait());

    m_store->addToHistory(QUrl(u"vnc://new"_s), u"new"_s);

    QCOMPARE(titles(), QStringList({u"history/new"_s}));
}

void BookmarkStoreTest::bookmarkConnectionWithoutPassword()
{
    m_store->addConnection(QUrl(u"vnc://alice:s3cret@host"_s));

    const KBookmark bookmark = m_store->find(u"vnc://alice@host"_s);
    QCOMPARE(bookmark.url().url(), u"vnc://alice@host"_s);
    QCOMPARE(bookmark.fullText(), u"vnc://alice@host"_s);
}

void BookmarkStoreTest::bookmarkConnectionOnce()
{
    const QUrl url(u"vnc://host"_s);
    m_store->addToHistory(url, u"visited"_s);

    m_store->addConnection(url);
    m_store->addConnection(url);

    QCOMPARE(titles(), QStringList({u"history/visited"_s, u"vnc://host"_s}));
}

QTEST_MAIN(BookmarkStoreTest)

#include "bookmarkstoretest.moc"
