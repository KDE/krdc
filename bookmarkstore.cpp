/*
    SPDX-FileCopyrightText: 2007 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "bookmarkstore.h"
#include "krdc_debug.h"

#include <KBookmarkManager>
#include <KLocalizedString>

#include <ranges>

static QString addressOf(const QUrl &url)
{
    return url.toDisplayString(QUrl::StripTrailingSlash);
}

BookmarkStore::BookmarkStore(const QString &file, QObject *parent)
    : QObject(parent)
    , m_manager(new KBookmarkManager(file, this))
{
    KBookmarkGroup root = m_manager->root();
    KBookmark bm = root.first();
    while (!bm.isNull() && !isHistoryFolder(bm)) { // get it also when user renamed it
        bm = root.next(bm);
    }

    if (bm.isNull()) {
        qCDebug(KRDC) << "History folder not found. Create it.";
        bm = root.createNewFolder(i18n("History"));
        bm.setMetaDataItem(QStringLiteral("krdc-history"), QStringLiteral("historyfolder"));
        m_manager->emitChanged();
    }

    m_historyGroup = bm.toGroup();
}

KBookmarkManager *BookmarkStore::manager() const
{
    return m_manager;
}

bool BookmarkStore::isHistoryFolder(const KBookmark &bookmark)
{
    return bookmark.metaDataItem(QStringLiteral("krdc-history")) == QLatin1String("historyfolder");
}

void BookmarkStore::addToHistory(const QUrl &url, const QString &title)
{
    const QUrl historyUrl = QUrl::fromUserInput(addressOf(url));
    for (KBookmark bm = m_historyGroup.first(); !bm.isNull(); bm = m_historyGroup.next(bm)) {
        if (bm.url() == historyUrl) {
            qCDebug(KRDC) << "Found URL. Move it at the history start.";
            m_historyGroup.moveBookmark(bm, KBookmark());
            bm.updateAccessMetadata();
            m_manager->emitChanged(m_historyGroup);
            return;
        }
    }

    qCDebug(KRDC) << "Add new history bookmark.";
    KBookmark bm = m_historyGroup.addBookmark(title.isEmpty() ? addressOf(historyUrl) : title, historyUrl, QString());
    bm.updateAccessMetadata();
    m_historyGroup.moveBookmark(bm, KBookmark());
    m_manager->emitChanged(m_historyGroup);
}

void BookmarkStore::renameInHistory(const QUrl &url, const QString &title)
{
    // History entries hold the address as addToHistory() stores it.
    const QUrl historyUrl = QUrl::fromUserInput(addressOf(url));
    for (KBookmark bm = m_historyGroup.first(); !bm.isNull(); bm = m_historyGroup.next(bm)) {
        if (bm.url() == historyUrl) {
            bm.setFullText(title.isEmpty() ? addressOf(url) : title);
            m_manager->emitChanged(m_historyGroup);
            return;
        }
    }
}

void BookmarkStore::add(const QUrl &url, const QString &title)
{
    m_manager->root().addBookmark(title, url, QString());
    m_manager->emitChanged();
}

void BookmarkStore::addConnection(const QUrl &url)
{
    const KBookmark bookmark = find(addressOf(url));
    if (!bookmark.isNull() && !isHistoryFolder(bookmark.parentGroup())) {
        return;
    }
    add(url.adjusted(QUrl::RemovePassword), addressOf(url));
}

void BookmarkStore::update(const QString &address, const QString &title, const QUrl &url)
{
    KBookmark bookmark = m_manager->findByAddress(address);
    if (bookmark.isNull() || bookmark.isGroup()) {
        return;
    }

    bookmark.setFullText(title);
    bookmark.setUrl(url);
    m_manager->emitChanged(bookmark.parentGroup());
}

void BookmarkStore::rename(const QString &url, const QString &title)
{
    const QStringList addresses = findAddresses(m_manager->root(), QUrl::fromUserInput(url));
    for (const QString &address : addresses) {
        KBookmark bm = m_manager->findByAddress(address);
        bm.setFullText(title);
        qCDebug(KRDC) << "Update" << bm.fullText();
    }
    m_manager->emitChanged();
}

void BookmarkStore::remove(const QString &url)
{
    removeAll(url, false, QString());
}

void BookmarkStore::removeFromBookmarks(const QString &url, const QString &title)
{
    removeAll(url, true, title);
}

void BookmarkStore::removeAll(const QString &url, bool keepHistory, const QString &historyTitle)
{
    // Last first: an address is a position, so a deletion changes the addresses that follow it.
    const QStringList addresses = findAddresses(m_manager->root(), QUrl::fromUserInput(url));
    for (const QString &address : addresses | std::views::reverse) {
        KBookmark bm = m_manager->findByAddress(address);
        if (keepHistory && isHistoryFolder(bm.parentGroup())) {
            if (!historyTitle.isEmpty()) {
                qCDebug(KRDC) << "Update" << bm.fullText();
                bm.setFullText(historyTitle);
            }
        } else if (!bm.isGroup()) { // please don't delete groups... happened in testing
            qCDebug(KRDC) << "Delete" << bm.fullText();
            bm.parentGroup().deleteBookmark(bm);
        }
    }

    m_manager->emitChanged();
}

KBookmark BookmarkStore::find(const QString &url) const
{
    KBookmark historyEntry;
    const QStringList addresses = findAddresses(m_manager->root(), QUrl::fromUserInput(url));
    for (const QString &address : addresses) {
        const KBookmark bookmark = m_manager->findByAddress(address);
        if (bookmark.isNull() || bookmark.isGroup()) {
            continue;
        }
        if (!isHistoryFolder(bookmark.parentGroup())) {
            return bookmark;
        }
        if (historyEntry.isNull()) {
            historyEntry = bookmark;
        }
    }
    return historyEntry;
}

QStringList BookmarkStore::findAddresses(const KBookmarkGroup &group, const QUrl &url)
{
    QStringList addresses;
    for (KBookmark bm = group.first(); !bm.isNull(); bm = group.next(bm)) {
        if (bm.isGroup()) {
            addresses.append(findAddresses(bm.toGroup(), url));
        }

        if (bm.url() == url) {
            addresses.append(bm.address());
        }
    }
    return addresses;
}
