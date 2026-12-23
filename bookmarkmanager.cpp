/*
    SPDX-FileCopyrightText: 2007 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "bookmarkmanager.h"
#include "bookmarkstore.h"
#include "mainwindow.h"

#include <KBookmarkAction>
#include <KBookmarkActionMenu>

#include <QStandardPaths>

BookmarkContextMenu::BookmarkContextMenu(const KBookmark &bookmark, KBookmarkManager *manager, KBookmarkOwner *owner, QWidget *parent)
    : KBookmarkContextMenu(bookmark, manager, owner, parent)
{
}

void BookmarkContextMenu::addActions()
{
    if (bookmark().isGroup()) {
        KBookmarkContextMenu::addActions();
        return;
    }

    addAction(KBookmarkContextMenu::tr("Copy Link Address", "@action:inmenu"), this, &KBookmarkContextMenu::slotCopyLocation);
    addAction(KBookmarkContextMenu::tr("Properties", "@action:inmenu"), this, [this]() {
        Q_EMIT editBookmark(bookmark().address(), bookmark().url());
    });

    addSeparator();
    addAction(QIcon::fromTheme(QStringLiteral("edit-delete")),
              KBookmarkContextMenu::tr("Delete Bookmark", "@action:inmenu"),
              this,
              &KBookmarkContextMenu::slotRemove);
}

BookmarkMenu::BookmarkMenu(KBookmarkManager *manager, KBookmarkOwner *owner, QMenu *parentMenu, BookmarkManager *bookmarkManager)
    : KBookmarkMenu(manager, owner, parentMenu)
    , m_bookmarkManager(bookmarkManager)
{
    removeAddBookmarkAction();
}

BookmarkMenu::BookmarkMenu(KBookmarkManager *manager, KBookmarkOwner *owner, QMenu *parentMenu, const QString &parentAddress, BookmarkManager *bookmarkManager)
    : KBookmarkMenu(manager, owner, parentMenu, parentAddress)
    , m_bookmarkManager(bookmarkManager)
{
}

QMenu *BookmarkMenu::contextMenu(QAction *action)
{
    auto *bookmarkAction = dynamic_cast<KBookmarkActionInterface *>(action);
    if (!bookmarkAction) {
        return nullptr;
    }

    auto *menu = new BookmarkContextMenu(bookmarkAction->bookmark(), manager(), owner());
    connect(menu, &BookmarkContextMenu::editBookmark, m_bookmarkManager, &BookmarkManager::editBookmark);

    return menu;
}

void BookmarkMenu::refill()
{
    KBookmarkMenu::refill();
    removeAddBookmarkAction();
}

QAction *BookmarkMenu::actionForBookmark(const KBookmark &bookmark)
{
    if (bookmark.isGroup()) {
        auto *actionMenu = new KBookmarkActionMenu(bookmark, this);
        m_actions.append(actionMenu);

        auto *subMenu = new BookmarkMenu(manager(), owner(), actionMenu->menu(), bookmark.address(), m_bookmarkManager);
        m_lstSubMenus.append(subMenu);
        return actionMenu;
    }

    if (bookmark.isSeparator()) {
        auto *separator = new QAction(this);
        separator->setSeparator(true);
        m_actions.append(separator);
        return separator;
    }

    auto *action = new KBookmarkAction(bookmark, owner(), this);
    m_actions.append(action);
    return action;
}

void BookmarkMenu::removeAddBookmarkAction()
{
    if (QAction *action = addBookmarkAction()) {
        parentMenu()->removeAction(action);
    }
}

BookmarkManager::BookmarkManager(KActionCollection *collection, QMenu *menu, MainWindow *parent)
    : QObject(parent)
    , KBookmarkOwner()
    , m_mainWindow(parent)
{
    const QString dir = QStandardPaths::locate(QStandardPaths::GenericDataLocation, QString(), QStandardPaths::LocateOption::LocateDirectory);
    const QString file = dir + QLatin1String("krdc/bookmarks.xml");

    m_store = new BookmarkStore(file, this);
    m_bookmarkMenu = new BookmarkMenu(m_store->manager(), this, menu, this);
    collection->addActions(menu->actions());
}

BookmarkManager::~BookmarkManager()
{
    delete m_bookmarkMenu;
}

void BookmarkManager::openBookmark(const KBookmark &bm, Qt::MouseButtons, Qt::KeyboardModifiers)
{
    Q_EMIT openUrl(bm.url(), false, bm.text());
}

void BookmarkManager::openFolderinTabs(const KBookmarkGroup &bookmarkGroup)
{
    KBookmark bm = bookmarkGroup.first();
    while (!bm.isNull()) {
        Q_EMIT openUrl(bm.url(), false, bm.text());
        bm = bookmarkGroup.next(bm);
    }
}

QUrl BookmarkManager::currentUrl() const
{
    RemoteView *view = m_mainWindow->currentRemoteView();
    if (view) {
        return QUrl(urlForView(view));
    } else {
        return QUrl();
    }
}

QString BookmarkManager::urlForView(RemoteView *view) const
{
    return view->connection()->url().toDisplayString(QUrl::UrlFormattingOption::StripTrailingSlash);
}

QString BookmarkManager::currentTitle() const
{
    return titleForUrl(currentUrl());
}

QString BookmarkManager::titleForUrl(const QUrl &url) const
{
    return url.toDisplayString(QUrl::UrlFormattingOption::StripTrailingSlash);
}

bool BookmarkManager::supportsTabs() const
{
    return true;
}

QList<KBookmarkOwner::FutureBookmark> BookmarkManager::currentBookmarkList() const
{
    QList<KBookmarkOwner::FutureBookmark> list;

    const QList<RemoteView *> views = m_mainWindow->remoteViewList();
    for (RemoteView *view : views) {
        const QUrl url = view->connection()->url().adjusted(QUrl::RemovePassword);
        const QString title = titleForUrl(url);
        KBookmarkOwner::FutureBookmark bookmark = KBookmarkOwner::FutureBookmark(title, url, QString());
        list.append(bookmark);
    }

    return list;
}

BookmarkStore *BookmarkManager::store() const
{
    return m_store;
}
