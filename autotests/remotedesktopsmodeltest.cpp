/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "../remotedesktopsmodel.h"
#include "../bookmarkstore.h"

#include <KBookmarkManager>

#include <QLocale>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace Qt::StringLiterals;

class RemoteDesktopsModelTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void init();
    void favoriteInHistoryIsOneEntry_data();
    void favoriteInHistoryIsOneEntry();
    void bookmarkMovedToHistoryHasNoVisits();
    void differentAddressesStaySeparate();
    void listFollowsStore();
    void oldRowsAreReadableBeforeReset();
    void toggleFavorite();

private:
    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<BookmarkStore> m_store;
};

static QModelIndex savedIndex(const RemoteDesktopsModel &model, int row, int column)
{
    return model.index(row, column, model.index(RemoteDesktopsModel::Saved, 0));
}

// All saved entries as "title <url>", sorted
static QStringList entries(const RemoteDesktopsModel &model)
{
    QStringList entries;
    for (int row = 0; row < model.rowCount(model.index(RemoteDesktopsModel::Saved, 0)); ++row) {
        const QModelIndex index = savedIndex(model, row, RemoteDesktopsModel::Title);
        entries << u"%1 <%2>"_s.arg(index.data().toString(), index.data(RemoteDesktopsModel::UrlRole).toString());
    }
    entries.sort();
    return entries;
}

void RemoteDesktopsModelTest::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
    QLocale::setDefault(QLocale::c());
}

void RemoteDesktopsModelTest::init()
{
    m_store.reset();
    m_dir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_dir->isValid());
    m_store = std::make_unique<BookmarkStore>(m_dir->filePath(u"bookmarks.xml"_s));
}

void RemoteDesktopsModelTest::favoriteInHistoryIsOneEntry_data()
{
    QTest::addColumn<bool>("favoriteFirst");

    // The user can move the history folder in the bookmark editor
    QTest::newRow("history folder first") << false;
    QTest::newRow("favorite first") << true;
}

void RemoteDesktopsModelTest::favoriteInHistoryIsOneEntry()
{
    QFETCH(bool, favoriteFirst);

    const QUrl url(u"vnc://megan"_s);
    m_store->addToHistory(url, u"visited"_s);
    KBookmark visited = m_store->find(url.url());
    visited.setMetaDataItem(u"time_added"_s, u"1000000000"_s); // in 2001
    visited.setMetaDataItem(u"time_visited"_s, u"1700000000"_s);
    visited.setMetaDataItem(u"visit_count"_s, u"7"_s);
    m_store->add(url, u"favorite"_s);
    if (favoriteFirst) {
        m_store->manager()->root().moveBookmark(m_store->find(url.url()), KBookmark());
    }

    const RemoteDesktopsModel model(nullptr, m_store.get());

    QCOMPARE(entries(model), QStringList({u"favorite <vnc://megan>"_s}));
    QCOMPARE(savedIndex(model, 0, RemoteDesktopsModel::Bookmark).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
    QCOMPARE(savedIndex(model, 0, RemoteDesktopsModel::LastConnected).data().toDateTime(), QDateTime::fromSecsSinceEpoch(1700000000));
    QCOMPARE(savedIndex(model, 0, RemoteDesktopsModel::VisitCount).data().toInt(), 7);
    const QString createdToolTip = savedIndex(model, 0, RemoteDesktopsModel::Created).data(Qt::ToolTipRole).toString();
    QVERIFY2(createdToolTip.contains(u"2001"_s), qPrintable(createdToolTip));
}

void RemoteDesktopsModelTest::bookmarkMovedToHistoryHasNoVisits()
{
    const QUrl url(u"vnc://megan"_s);
    m_store->addToHistory(url);
    m_store->find(url.url()).parentGroup().addBookmark(u"moved"_s, QUrl(u"vnc://moved"_s), QString());

    const RemoteDesktopsModel model(nullptr, m_store.get());

    QCOMPARE(savedIndex(model, 1, RemoteDesktopsModel::VisitCount).data().toInt(), 0);
}

void RemoteDesktopsModelTest::differentAddressesStaySeparate()
{
    m_store->add(QUrl(u"vnc://megan"_s), u"favorite"_s);
    m_store->addToHistory(QUrl(u"rdp://megan"_s), u"protocol"_s);
    m_store->addToHistory(QUrl(u"vnc://alice@megan"_s), u"user"_s);
    m_store->addToHistory(QUrl(u"vnc://megan:5901"_s), u"port"_s);

    const RemoteDesktopsModel model(nullptr, m_store.get());

    QCOMPARE(entries(model),
             QStringList({u"favorite <vnc://megan>"_s, u"port <vnc://megan:5901>"_s, u"protocol <rdp://megan>"_s, u"user <vnc://alice@megan>"_s}));
}

void RemoteDesktopsModelTest::listFollowsStore()
{
    const QUrl megan(u"vnc://megan"_s);
    const QUrl other(u"vnc://other"_s);
    const RemoteDesktopsModel model(nullptr, m_store.get());

    m_store->add(megan, u"megan"_s);
    m_store->addToHistory(other, u"other"_s);
    QCOMPARE(entries(model), QStringList({u"megan <vnc://megan>"_s, u"other <vnc://other>"_s}));

    m_store->rename(other.url(), u"renamed"_s);
    QCOMPARE(entries(model), QStringList({u"megan <vnc://megan>"_s, u"renamed <vnc://other>"_s}));

    m_store->remove(megan.url());
    QCOMPARE(entries(model), QStringList({u"renamed <vnc://other>"_s}));
}

// The list views restore the selection by the URL they read here
void RemoteDesktopsModelTest::oldRowsAreReadableBeforeReset()
{
    m_store->addToHistory(QUrl(u"vnc://megan"_s));
    const RemoteDesktopsModel model(nullptr, m_store.get());
    QString oldUrl;
    connect(&model, &QAbstractItemModel::modelAboutToBeReset, this, [&]() {
        oldUrl = savedIndex(model, 0, RemoteDesktopsModel::Title).data(RemoteDesktopsModel::UrlRole).toString();
    });

    m_store->addToHistory(QUrl(u"vnc://other"_s)); // now the first row

    QCOMPARE(oldUrl, u"vnc://megan"_s);
}

void RemoteDesktopsModelTest::toggleFavorite()
{
    const QUrl url(u"vnc://megan"_s);
    m_store->addToHistory(url, u"visited"_s);
    RemoteDesktopsModel model(nullptr, m_store.get());

    QVERIFY(model.setData(savedIndex(model, 0, RemoteDesktopsModel::Bookmark), Qt::Checked, Qt::CheckStateRole));
    const KBookmark favorite = m_store->find(url.url());
    QVERIFY(!BookmarkStore::isHistoryFolder(favorite.parentGroup()));
    QCOMPARE(favorite.fullText(), u"visited"_s);

    QVERIFY(model.setData(savedIndex(model, 0, RemoteDesktopsModel::Bookmark), Qt::Unchecked, Qt::CheckStateRole));
    QVERIFY(BookmarkStore::isHistoryFolder(m_store->find(url.url()).parentGroup()));
    QCOMPARE(entries(model), QStringList({u"visited <vnc://megan>"_s}));
    QCOMPARE(savedIndex(model, 0, RemoteDesktopsModel::Bookmark).data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
}

QTEST_GUILESS_MAIN(RemoteDesktopsModelTest)

#include "remotedesktopsmodeltest.moc"
