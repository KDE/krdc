/*
    SPDX-FileCopyrightText: 2008 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2009 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef REMOTEDESKTOPSMODEL_H
#define REMOTEDESKTOPSMODEL_H

#include <QAbstractItemModel>
#include <QDateTime>

#include <array>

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
    bool bookmarked = false;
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

/** The known connections. The top-level rows are the groups, in the order of the Group enum. */
class RemoteDesktopsModel : public QAbstractItemModel
{
    Q_OBJECT

public:
    explicit RemoteDesktopsModel(QObject *parent, BookmarkStore *store);

    enum Group {
        Saved, ///< Bookmarks and history
        Discovered, ///< Announced on the network, but not saved
    };

    enum DisplayItems {
        Title,
        LastConnected,
        VisitCount,
        Created,
        Source,
        Bookmark,
        ColumnCount,
    };

    enum DataRole {
        UrlRole = 10001,
        FilterTextRole,
        TitleRole,
        SourceRole,
    };

    QModelIndex index(int row, int column, const QModelIndex &parent = QModelIndex()) const override;
    QModelIndex parent(const QModelIndex &index) const override;
    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    bool setData(const QModelIndex &index, const QVariant &value, int role = Qt::EditRole) override;
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

private:
    QVariant groupData(const QModelIndex &index, int role) const;
    std::array<QList<RemoteDesktop>, 2> m_groups;
    QList<RemoteDesktop> m_announced; // includes saved ones, which the Discovered group leaves out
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
