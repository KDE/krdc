/*
    SPDX-FileCopyrightText: 2008 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2009 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "remotedesktopsmodel.h"
#include "bookmarkstore.h"
#include "krdc_debug.h"

#include <KBookmarkManager>
#include <KFormat>
#include <KLocalizedString>
#ifdef BUILD_ZEROCONF
#include <KDNSSD/RemoteService>
#include <KDNSSD/ServiceBrowser>
#include <kdnssd_version.h>
#endif
#include <QLoggingCategory>
#include <QObject>
#include <QStandardPaths>

RemoteDesktopsModel::RemoteDesktopsModel(QObject *parent, BookmarkStore *store)
    : QAbstractItemModel(parent)
    , m_store(store)
{
    connect(m_store->manager(), &KBookmarkManager::changed, this, &RemoteDesktopsModel::rebuild);
    buildModelFromBookmarkGroup(m_store->manager()->root());

#ifdef BUILD_ZEROCONF
    // Add RDP if it starts announcing via Zeroconf:
    m_protocols[QStringLiteral("_rfb._tcp")] = QStringLiteral("vnc");

    zeroconfBrowser = new KDNSSD::ServiceBrowser(QStringLiteral("_rfb._tcp"), true);
    connect(zeroconfBrowser, &KDNSSD::ServiceBrowser::finished, this, &RemoteDesktopsModel::servicesChanged);
    zeroconfBrowser->startBrowse();
    qCDebug(KRDC) << "Browsing for zeroconf hosts.";
#endif
}

int RemoteDesktopsModel::columnCount(const QModelIndex &) const
{
    return ColumnCount;
}

// The internal ID is 0 for a group, and 1 + the row of its group for a connection
QModelIndex RemoteDesktopsModel::index(int row, int column, const QModelIndex &parent) const
{
    if (!hasIndex(row, column, parent)) {
        return QModelIndex();
    }
    return createIndex(row, column, parent.isValid() ? quintptr(parent.row() + 1) : 0);
}

QModelIndex RemoteDesktopsModel::parent(const QModelIndex &index) const
{
    if (!index.isValid() || index.internalId() == 0) {
        return QModelIndex();
    }
    return createIndex(int(index.internalId()) - 1, 0, quintptr(0));
}

int RemoteDesktopsModel::rowCount(const QModelIndex &parent) const
{
    if (!parent.isValid()) {
        return m_groups.size();
    }
    if (parent.parent().isValid() || parent.column() > 0) {
        return 0;
    }
    return m_groups[parent.row()].size();
}

Qt::ItemFlags RemoteDesktopsModel::flags(const QModelIndex &index) const
{
    if (!index.isValid()) {
        return Qt::NoItemFlags;
    }
    // Selectable, so the keyboard can move through the list
    Qt::ItemFlags flags = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
    if (index.parent().isValid()) {
        flags |= Qt::ItemNeverHasChildren; // or the view may expand and collapse connections too
        flags.setFlag(Qt::ItemIsUserCheckable, index.column() == RemoteDesktopsModel::Bookmark);
    }
    return flags;
}

bool RemoteDesktopsModel::setData(const QModelIndex &index, const QVariant &value, int role)
{
    if (index.parent().isValid() && role == Qt::CheckStateRole && index.column() == RemoteDesktopsModel::Bookmark) {
        bool checked = (Qt::CheckState)value.toUInt() == Qt::Checked;
        const RemoteDesktop rd = m_groups[index.parent().row()].at(index.row()); // a copy, as the store resets the model
        if (checked) {
            m_store->add(QUrl(rd.url), rd.title);
        } else {
            m_store->removeFromBookmarks(rd.url, rd.title);
        }
        return true;
    }
    return false;
}

QVariant RemoteDesktopsModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid()) {
        return QVariant();
    }

    if (!index.parent().isValid()) {
        return groupData(index, role);
    }

    const RemoteDesktop &item = m_groups[index.parent().row()].at(index.row());

    switch (role) {
    case Qt::DisplayRole:
        switch (index.column()) {
        case RemoteDesktopsModel::Bookmark:
            return item.bookmarked;
        case RemoteDesktopsModel::Title:
            return item.title;
        case RemoteDesktopsModel::LastConnected:
            return QVariant(item.lastConnected);
        case RemoteDesktopsModel::VisitCount:
            return item.visits;
        case RemoteDesktopsModel::Created:
            if (item.created.isNull()) {
                return QVariant();
            }
            return QLocale().toString(item.created.toLocalTime(), QLocale::FormatType::ShortFormat);
        case RemoteDesktopsModel::Source:
            switch (item.source) {
            case RemoteDesktop::Bookmarks:
                return i18nc("Where each displayed link comes from", "Bookmarks");
            case RemoteDesktop::History:
                return i18nc("Where each displayed link comes from", "History");
            case RemoteDesktop::Zeroconf:
                return i18nc("Where each displayed link comes from", "Zeroconf");
            case RemoteDesktop::None:
                return i18nc("Where each displayed link comes from", "None");
            }
            // fall-through
        default:
            return QVariant();
        }

    case Qt::CheckStateRole:
        if (index.column() == RemoteDesktopsModel::Bookmark) {
            return item.bookmarked ? Qt::Checked : Qt::Unchecked;
        }
        return QVariant();

    case Qt::ToolTipRole:
        switch (index.column()) {
        case RemoteDesktopsModel::Bookmark:
            if (item.bookmarked) {
                return i18nc("Remove the selected url from the bookarks menu", "Remove the bookmark for %1.", item.title);
            }
            return i18nc("Add the selected url to the bookmarks menu", "Bookmark %1.", item.title);
        case RemoteDesktopsModel::LastConnected:
            if (!item.lastConnected.isNull()) {
                return QLocale().toString(item.lastConnected.toLocalTime(), QLocale::FormatType::LongFormat);
            }
            break; // else show default tooltip
        case RemoteDesktopsModel::Created:
            if (!item.created.isNull()) {
                return QLocale().toString(item.created.toLocalTime(), QLocale::FormatType::LongFormat);
            }
            break; // else show default tooltip
        default:
            break;
        }
        return item.url; // use the url for the tooltip

    case UrlRole:
        return item.url;

    case FilterTextRole:
        return QUrl::fromPercentEncoding(QString(item.url + item.title).toUtf8());

    case TitleRole:
        return item.title;

    case SourceRole:
        return static_cast<int>(item.source);

    default:
        return QVariant();
    }
}

QVariant RemoteDesktopsModel::groupData(const QModelIndex &index, int role) const
{
    if (index.column() != RemoteDesktopsModel::Title || role != Qt::DisplayRole) {
        return QVariant();
    }
    const auto count = m_groups[index.row()].size();
    if (index.row() == Saved) {
        return i18nc("Group in the connections list: bookmarks and history, %1 is their number", "Saved (%1)", count);
    }
    return i18nc("Group in the connections list: hosts found on the network, %1 is their number", "Discovered (%1)", count);
}

QVariant RemoteDesktopsModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation == Qt::Horizontal && section == RemoteDesktopsModel::Bookmark && (role == Qt::ToolTipRole || role == Qt::AccessibleTextRole)) {
        return i18nc("Header of the connections list, whether the connection is bookmarked", "Bookmark");
    }
    if (orientation == Qt::Horizontal && role == Qt::DisplayRole) {
        switch (section) {
        case RemoteDesktopsModel::Bookmark:
            return QVariant(); // the column is too small for a header
        case RemoteDesktopsModel::Title:
            return i18nc("Header of the connections list, title/url for remote connection", "Remote Desktop");
        case RemoteDesktopsModel::LastConnected:
            return i18nc("Header of the connections list, the last time this connection was initiated", "Last Connected");
        case RemoteDesktopsModel::VisitCount:
            return i18nc("Header of the connections list, the number of times this connection has been visited", "Visits");
        case RemoteDesktopsModel::Created:
            return i18nc("Header of the connections list, the time when this entry was created", "Created");
        case RemoteDesktopsModel::Source:
            return i18nc("Header of the connections list, where this entry comes from", "Source");
        }
    }
    return QVariant();
}

void RemoteDesktopsModel::rebuild()
{
    // Begin first, so views can still read the old rows
    beginResetModel();
    QList<RemoteDesktop> &saved = m_groups[Saved];
    QList<RemoteDesktop> &discovered = m_groups[Discovered];
    saved.clear();
    discovered.clear();
    buildModelFromBookmarkGroup(m_store->manager()->root());
    for (const RemoteDesktop &item : std::as_const(m_announced)) {
        if (!saved.contains(item) && !discovered.contains(item)) {
            discovered.append(item);
        }
    }
    endResetModel();
}

// Danger Will Roobinson, confusing code ahead!
void RemoteDesktopsModel::buildModelFromBookmarkGroup(const KBookmarkGroup &group)
{
    QList<RemoteDesktop> &saved = m_groups[Saved];
    KBookmark bm = group.first();
    while (!bm.isNull()) {
        if (bm.isGroup()) {
            // recurse subfolders and treat it special if it is the history folder
            buildModelFromBookmarkGroup(bm.toGroup());
        } else { // not a group

            RemoteDesktop item;
            item.title = bm.fullText();
            item.url = bm.url().url();
            int index = saved.indexOf(item); // search for this url to see if we need to update it
            bool newItem = index < 0; // do we need to create a new item?

            // we want to merge all copies of a url into one link, so if the item exists, update it
            if (BookmarkStore::isHistoryFolder(group)) {
                // set source and bookmarked (will override later if needed)
                item.source = RemoteDesktop::History;
                item.bookmarked = false;

                // since we are in the history folder collect statistics and add them
                bool ok = false;
                // first the created datetime
                const QDateTime created = QDateTime::fromSecsSinceEpoch(bm.metaDataItem(QStringLiteral("time_added")).toLongLong(&ok));
                if (ok) {
                    (newItem ? item : saved[index]).created = created;
                }
                // then the last visited datetime
                ok = false;
                const QDateTime connected = QDateTime::fromSecsSinceEpoch(bm.metaDataItem(QStringLiteral("time_visited")).toLongLong(&ok));
                if (ok) {
                    (newItem ? item : saved[index]).lastConnected = connected;
                }
                // finally the visited count
                ok = false;
                int visits = bm.metaDataItem(QStringLiteral("visit_count")).toInt(&ok);
                if (ok) {
                    (newItem ? item : saved[index]).visits = visits;
                }
            } else {
                if (newItem) {
                    // if this is a new item, just add the rest of the required data
                    item.lastConnected = QDateTime();
                    item.created = QDateTime();
                    item.visits = 0;
                    item.bookmarked = true;
                    item.source = RemoteDesktop::Bookmarks;
                } else {
                    // otherwise override these fields with the info from the bookmark
                    saved[index].title = bm.fullText();
                    saved[index].bookmarked = true;
                    saved[index].source = RemoteDesktop::Bookmarks;
                }
            }
            // if we have a new item, add it
            if (newItem) {
                saved.append(item);
            }
        }
        bm = group.next(bm); // next item in the group
    }
}

#ifdef BUILD_ZEROCONF
void RemoteDesktopsModel::servicesChanged()
{
    // redo list because it is easier than finding and removing one that disappeared
    const QList<KDNSSD::RemoteService::Ptr> services = zeroconfBrowser->services();
    QUrl url;
    m_announced.clear();
    for (const KDNSSD::RemoteService::Ptr &service : services) {
        url.setScheme(m_protocols[service->type()].toLower());
        url.setHost(service->hostName());
        url.setPort(service->port());

        RemoteDesktop item;
        item.url = url.url();
        item.title = service->serviceName();
        item.source = RemoteDesktop::Zeroconf;
        item.created = QDateTime::currentDateTime();
        m_announced.append(item);
    }
    rebuild();
}
#endif
