/*
    SPDX-FileCopyrightText: 2007 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef BOOKMARKSTORE_H
#define BOOKMARKSTORE_H

#include <KBookmark>

#include <QObject>
#include <QUrl>

class KBookmarkManager;

/** The bookmarks and the connection history, which is a folder of the same bookmark file. */
class BookmarkStore : public QObject
{
    Q_OBJECT

public:
    explicit BookmarkStore(const QString &file, QObject *parent = nullptr);

    KBookmarkManager *manager() const;

    static bool isHistoryFolder(const KBookmark &bookmark);

    /** Adds @p url to the history, or moves it to the top; a new entry gets @p title, if given. */
    void addToHistory(const QUrl &url, const QString &title = QString());
    /** Names the history entry of @p url @p title, or its address when @p title is empty. */
    void renameInHistory(const QUrl &url, const QString &title);

    void add(const QUrl &url, const QString &title);
    /** Bookmarks the open connection to @p url by its address, without the password it may contain. */
    void addConnection(const QUrl &url);
    void update(const QString &address, const QString &title, const QUrl &url);
    /** Renames all bookmarks and history entries of @p url. */
    void rename(const QString &url, const QString &title);
    /** Removes all bookmarks and history entries of @p url. */
    void remove(const QString &url);
    /** Removes the bookmarks of @p url, but keeps its history entry and names that @p title, unless empty. */
    void removeFromBookmarks(const QString &url, const QString &title);
    /** A bookmark of @p url, or its history entry if it has no bookmark. */
    KBookmark find(const QString &url) const;

private:
    // Created if missing. Don't keep it: the manager replaces all bookmarks when the file changes outside KRDC.
    KBookmarkGroup historyFolder();
    // All bookmarks of a URL in document order, as KBookmark::address()
    static QStringList findAddresses(const KBookmarkGroup &group, const QUrl &url);
    void removeAll(const QString &url, bool keepHistory, const QString &historyTitle);

    KBookmarkManager *m_manager;
};

#endif
