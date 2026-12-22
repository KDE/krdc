/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2009-2010 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef CONNECTIONLISTVIEW_H
#define CONNECTIONLISTVIEW_H

#include <QTableView>

class BookmarkStore;
class RemoteDesktopsModel;

class QMenu;
class QSortFilterProxyModel;

/** The bookmarks, history and discovered hosts, with a context menu to connect to and edit them. */
class ConnectionListView : public QTableView
{
    Q_OBJECT
public:
    enum class Style {
        NamesOnly,
        Details, ///< The user can sort and choose the columns, which is saved in the settings
    };

    ConnectionListView(RemoteDesktopsModel *model, BookmarkStore *store, Style style, QWidget *parent = nullptr);

    void setFilter(const QString &text);

Q_SIGNALS:
    void connectRequested(const QString &url, const QString &name);
    void settingsRequested(const QString &url);

protected:
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    void setUpDetails();
    void requestConnection(const QModelIndex &index);
    void addListOptions(QMenu &menu);
    void addColumnActions(QMenu &menu);
    QString columnName(int column) const;
    void saveSort(int column, Qt::SortOrder order);

    BookmarkStore *const m_store;
    const Style m_style;
    QSortFilterProxyModel *const m_proxy;
    QString m_urlBeforeReset;
};

#endif
