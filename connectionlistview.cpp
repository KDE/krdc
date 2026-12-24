/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2009-2010 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "connectionlistview.h"
#include "bookmarkstore.h"
#include "connectiondelegate.h"
#include "remotedesktopsmodel.h"
#include "settings.h"

#include <KLocalizedString>
#include <KMessageBox>
#include <KStandardGuiItem>

#include <QActionGroup>
#include <QContextMenuEvent>
#include <QHeaderView>
#include <QIcon>
#include <QInputDialog>
#include <QMenu>
#include <QSortFilterProxyModel>

namespace
{
class ConnectionListProxy : public QSortFilterProxyModel
{
    Q_OBJECT

public:
    using QSortFilterProxyModel::QSortFilterProxyModel;

protected:
    // A group shows when one of its connections does
    bool filterAcceptsRow(int row, const QModelIndex &parent) const override
    {
        return parent.isValid() && QSortFilterProxyModel::filterAcceptsRow(row, parent);
    }

    // The groups keep their order
    bool lessThan(const QModelIndex &left, const QModelIndex &right) const override
    {
        if (!left.parent().isValid()) {
            return (left.row() < right.row()) == (sortOrder() == Qt::AscendingOrder);
        }
        return QSortFilterProxyModel::lessThan(left, right);
    }
};

// The settings count from the bookmark column, which used to be the first and is now the last
int savedColumn(int column)
{
    return (column + 1) % RemoteDesktopsModel::ColumnCount;
}

int columnFromSaved(int saved)
{
    return (saved + RemoteDesktopsModel::ColumnCount - 1) % RemoteDesktopsModel::ColumnCount;
}
}

ConnectionListView::ConnectionListView(RemoteDesktopsModel *model, BookmarkStore *store, Style style, QWidget *parent)
    : QTreeView(parent)
    , m_store(store)
    , m_style(style)
    , m_proxy(new ConnectionListProxy(this))
{
    m_proxy->setSourceModel(model);
    m_proxy->setFilterCaseSensitivity(Qt::CaseInsensitive);
    m_proxy->setFilterRole(RemoteDesktopsModel::FilterTextRole);
    m_proxy->setRecursiveFilteringEnabled(true);
    setModel(m_proxy);

    setAccessibleName(i18nc("@label", "Remote desktops"));
    setUniformRowHeights(true);
    header()->setSectionsMovable(false);

    // Bookmark changes reset the model and invalidate its indexes.
    connect(m_proxy, &QAbstractItemModel::modelAboutToBeReset, this, [this]() {
        const QModelIndex current = m_proxy->mapToSource(currentIndex());
        m_urlBeforeReset = current.data(RemoteDesktopsModel::UrlRole).toString();
        m_groupBeforeReset = current.parent().isValid() ? current.parent().row() : current.row();
    });
    connect(m_proxy, &QAbstractItemModel::modelReset, this, [this]() {
        restoreCollapsedGroups();
        if (!m_urlBeforeReset.isEmpty()) {
            const auto matches = m_proxy->match(m_proxy->index(0, RemoteDesktopsModel::Title),
                                                RemoteDesktopsModel::UrlRole,
                                                m_urlBeforeReset,
                                                1,
                                                Qt::MatchExactly | Qt::MatchRecursive);
            // Selecting a connection expands its group
            if (!matches.isEmpty() && isExpanded(matches.first().parent())) {
                setCurrentIndex(matches.first());
                return;
            }
        }
        setCurrentIndex(m_proxy->mapFromSource(m_proxy->sourceModel()->index(m_groupBeforeReset, RemoteDesktopsModel::Title)));
    });

    // Double or single click, per the desktop setting, and Enter
    connect(this, &QAbstractItemView::activated, this, &ConnectionListView::requestConnection);

    if (m_style == Style::Details) {
        setUpDetails();
    } else {
        setHeaderHidden(true);
        for (int column = 0; column < m_proxy->columnCount(); ++column) {
            setColumnHidden(column, column != RemoteDesktopsModel::Title);
        }
        sortByColumn(RemoteDesktopsModel::Title, Qt::AscendingOrder);
    }

    restoreCollapsedGroups();
    connect(this, &QTreeView::expanded, this, [this](const QModelIndex &group) {
        saveCollapsedGroup(group, false);
    });
    connect(this, &QTreeView::collapsed, this, [this](const QModelIndex &group) {
        saveCollapsedGroup(group, true);
    });
    // The other list changed them
    connect(Settings::self(), &Settings::configChanged, this, &ConnectionListView::restoreCollapsedGroups);
}

void ConnectionListView::setUpDetails()
{
    setItemDelegate(new ConnectionDelegate(this));
    setAlternatingRowColors(true);
    setSortingEnabled(true);
    sortByColumn(columnFromSaved(Settings::connectionListSortColumn()), Qt::SortOrder(Settings::connectionListSortOrder()));
    const QList<int> hiddenColumns = Settings::connectionListHiddenColumns();
    for (int saved : hiddenColumns) {
        const int column = columnFromSaved(saved);
        if (column != RemoteDesktopsModel::Title) {
            hideColumn(column);
        }
    }

    QHeaderView *header = this->header();
    header->setStretchLastSection(false);
    expandAll(); // so the columns fit all connections
    header->resizeSections(QHeaderView::ResizeToContents);
    header->setSectionResizeMode(RemoteDesktopsModel::Title, QHeaderView::Stretch);
    connect(header, &QHeaderView::sortIndicatorChanged, this, &ConnectionListView::saveSort);
    header->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(header, &QWidget::customContextMenuRequested, this, [this, header](const QPoint &pos) {
        QMenu menu(header);
        addColumnActions(menu);
        menu.exec(header->mapToGlobal(pos));
    });
}

void ConnectionListView::setFilter(const QString &text)
{
    m_proxy->setFilterFixedString(text);
    restoreCollapsedGroups();
}

QModelIndex ConnectionListView::firstEntry() const
{
    const QModelIndex group = m_proxy->index(0, 0);
    return m_proxy->index(0, RemoteDesktopsModel::Title, isExpanded(group) ? group : QModelIndex());
}

void ConnectionListView::restoreCollapsedGroups()
{
    const bool filtering = !m_proxy->filterRegularExpression().pattern().isEmpty();
    const QList<int> collapsed = Settings::connectionListCollapsedGroups();
    for (int row = 0; row < m_proxy->rowCount(); ++row) {
        const QModelIndex group = m_proxy->index(row, 0);
        setExpanded(group, filtering || !collapsed.contains(m_proxy->mapToSource(group).row()));
    }
}

void ConnectionListView::saveCollapsedGroup(const QModelIndex &group, bool collapsed)
{
    if (!m_proxy->filterRegularExpression().pattern().isEmpty()) {
        return; // filtering expands all groups
    }
    const int id = m_proxy->mapToSource(group).row();
    QList<int> groups = Settings::connectionListCollapsedGroups();
    if (groups.contains(id) == collapsed) {
        return;
    }
    if (collapsed) {
        groups << id;
    } else {
        groups.removeAll(id);
    }
    Settings::setConnectionListCollapsedGroups(groups);
    Settings::self()->save();
}

void ConnectionListView::requestConnection(const QModelIndex &index)
{
    const QString url = index.data(RemoteDesktopsModel::UrlRole).toString();
    if (!url.isEmpty()) {
        Q_EMIT connectRequested(url, index.data(RemoteDesktopsModel::TitleRole).toString());
    }
}

void ConnectionListView::contextMenuEvent(QContextMenuEvent *event)
{
    const bool keyboard = event->reason() == QContextMenuEvent::Keyboard;
    QPoint menuPosition = event->globalPos();
    const QPersistentModelIndex index = keyboard ? currentIndex() : indexAt(viewport()->mapFromGlobal(menuPosition));
    if (keyboard) {
        QPoint anchor = viewport()->rect().topLeft();
        if (index.isValid()) {
            scrollTo(index);
            anchor = visualRect(index).intersected(viewport()->rect()).center();
        }
        menuPosition = viewport()->mapToGlobal(anchor);
    }

    const bool showListOptions = m_style == Style::Details;
    QMenu menu(this);
    if (!index.parent().isValid()) {
        if (showListOptions) {
            addListOptions(menu);
            menu.exec(menuPosition);
        }
        return;
    }

    setCurrentIndex(index);

    const QString url = index.data(RemoteDesktopsModel::UrlRole).toString();
    const QString title = index.data(RemoteDesktopsModel::TitleRole).toString();
    const int source = index.data(RemoteDesktopsModel::SourceRole).toInt();
    const bool canEdit = source == RemoteDesktop::Bookmarks || source == RemoteDesktop::History;

    const QAction *connectAction = menu.addAction(QIcon::fromTheme(QStringLiteral("network-connect")), i18nc("@action:inmenu", "Co&nnect"));
    QAction *renameAction = menu.addAction(QIcon::fromTheme(QStringLiteral("edit-rename")), i18nc("@action:inmenu", "&Rename…"));
    renameAction->setEnabled(canEdit);
    const QAction *settingsAction = menu.addAction(QIcon::fromTheme(QStringLiteral("configure")), i18nc("@action:inmenu", "&Host Settings…"));

    const QPersistentModelIndex bookmarkIndex = index.sibling(index.row(), RemoteDesktopsModel::Bookmark);
    QAction *bookmarkAction =
        menu.addAction(QIcon::fromTheme(QStringLiteral("bookmarks")), i18nc("@action:inmenu whether the connection is bookmarked", "Boo&kmark"));
    bookmarkAction->setCheckable(true);
    bookmarkAction->setChecked(bookmarkIndex.data(Qt::CheckStateRole).toInt() == Qt::Checked);
    menu.addSeparator();
    QAction *deleteAction = menu.addAction(QIcon::fromTheme(QStringLiteral("edit-delete")), i18nc("@action:inmenu", "&Delete"));
    deleteAction->setEnabled(canEdit);
    if (showListOptions) {
        menu.addSeparator();
        addListOptions(menu);
    }

    QAction *selectedAction = menu.exec(menuPosition);
    if (!index.isValid()) {
        return;
    }

    if (selectedAction == connectAction) {
        requestConnection(index);
    } else if (selectedAction == renameAction) {
        bool ok = false;
        const QString newTitle = QInputDialog::getText(this, i18n("Rename %1", title), i18n("Rename %1 to", title), QLineEdit::EchoMode::Normal, title, &ok);
        if (ok && !newTitle.isEmpty()) {
            m_store->rename(url, newTitle);
        }
    } else if (selectedAction == settingsAction) {
        Q_EMIT settingsRequested(url);
    } else if (selectedAction == bookmarkAction) {
        m_proxy->setData(bookmarkIndex, bookmarkAction->isChecked() ? Qt::Checked : Qt::Unchecked, Qt::CheckStateRole);
    } else if (selectedAction == deleteAction) {
        if (KMessageBox::warningContinueCancel(this, i18n("Are you sure you want to delete %1?", url), i18n("Delete %1", title), KStandardGuiItem::del())
            == KMessageBox::Continue) {
            m_store->remove(url);
        }
    }
}

void ConnectionListView::addListOptions(QMenu &menu)
{
    auto *sortMenu = menu.addMenu(i18nc("@title:menu", "Sort &By"));
    QHeaderView *header = this->header();
    auto *sortColumns = new QActionGroup(sortMenu);
    for (int column = 0; column < m_proxy->columnCount(); ++column) {
        if (isColumnHidden(column)) {
            continue;
        }
        QAction *action = sortMenu->addAction(columnName(column));
        sortColumns->addAction(action);
        action->setCheckable(true);
        action->setChecked(column == header->sortIndicatorSection());
        connect(action, &QAction::triggered, this, [this, header, column]() {
            sortByColumn(column, header->sortIndicatorOrder());
        });
    }
    sortMenu->addSeparator();
    QAction *descending = sortMenu->addAction(i18nc("@action:inmenu", "&Descending"));
    descending->setCheckable(true);
    descending->setChecked(header->sortIndicatorOrder() == Qt::DescendingOrder);
    connect(descending, &QAction::toggled, this, [this, header](bool checked) {
        sortByColumn(header->sortIndicatorSection(), checked ? Qt::DescendingOrder : Qt::AscendingOrder);
    });
    addColumnActions(*menu.addMenu(i18nc("@title:menu", "&Columns")));
}

void ConnectionListView::addColumnActions(QMenu &menu)
{
    for (int column = 0; column < m_proxy->columnCount(); ++column) {
        QAction *action = menu.addAction(columnName(column));
        action->setCheckable(true);
        action->setChecked(!isColumnHidden(column));
        action->setEnabled(column != RemoteDesktopsModel::Title);
        connect(action, &QAction::toggled, this, [this, column](bool visible) {
            setColumnHidden(column, !visible);
            if (visible) {
                resizeColumnToContents(column);
            }

            QList<int> hidden;
            for (int i = 0; i < m_proxy->columnCount(); ++i) {
                if (isColumnHidden(i)) {
                    hidden << savedColumn(i);
                }
            }
            Settings::setConnectionListHiddenColumns(hidden);
            Settings::self()->save();
        });
    }
}

QString ConnectionListView::columnName(int column) const
{
    const QString name = m_proxy->headerData(column, Qt::Horizontal, Qt::DisplayRole).toString();
    return name.isEmpty() ? m_proxy->headerData(column, Qt::Horizontal, Qt::ToolTipRole).toString() : name;
}

void ConnectionListView::saveSort(int column, Qt::SortOrder order)
{
    Settings::setConnectionListSortColumn(savedColumn(column));
    Settings::setConnectionListSortOrder(order);
    Settings::self()->save();
}

#include "connectionlistview.moc"
