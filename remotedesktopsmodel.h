/*
    SPDX-FileCopyrightText: 2008 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2009 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef REMOTEDESKTOPSMODEL_H
#define REMOTEDESKTOPSMODEL_H

#include <QAbstractTableModel>
#include <QDateTime>

class BookmarkStore;
class KBookmarkGroup;

#ifdef BUILD_ZEROCONF
namespace KDNSSD
{
class ServiceBrowser;
}
#endif

struct RemoteDesktop {
public:
    enum Source {
        None = 0x0,
        Bookmarks = 0x1,
        History = 0x2,
        Zeroconf = 0x4
    };
    QString title;
    QString url;
    QDateTime lastConnected;
    QDateTime created;
    int visits = 0;
    RemoteDesktop::Source source = None;
    bool favorite = false;
    bool operator<(const RemoteDesktop &rd) const
    {
        if (lastConnected == rd.lastConnected) {
            return url < rd.url;
        }
        return rd.lastConnected < lastConnected; // seems backward but gets the desired result
    }
    bool operator==(const RemoteDesktop &rd) const
    {
        return url == rd.url;
    }
};

class RemoteDesktopsModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    explicit RemoteDesktopsModel(QObject *parent, BookmarkStore *store);

    enum DisplayItems {
        Favorite,
        Title,
        LastConnected,
        VisitCount,
        Created,
        Source
    };

    enum DataRole {
        UrlRole = 10001,
        FilterTextRole,
        TitleRole,
        SourceRole,
    };

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    bool setData(const QModelIndex &index, const QVariant &value, int role = Qt::EditRole) override;
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

private:
    QList<RemoteDesktop> remoteDesktops;
    QList<RemoteDesktop> m_discovered; // shown unless bookmarked or in the history
    QString getLastConnectedString(QDateTime lastConnected, bool fuzzy = false) const;
    void buildModelFromBookmarkGroup(const KBookmarkGroup &group);
    BookmarkStore *m_store;

#ifdef BUILD_ZEROCONF
    KDNSSD::ServiceBrowser *zeroconfBrowser;
    QHash<QString, QString> m_protocols;
#endif

private Q_SLOTS:
    void rebuild();
#ifdef BUILD_ZEROCONF
    void servicesChanged();
#endif
};

#endif
