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

ConnectionListView::ConnectionListView(RemoteDesktopsModel *model, BookmarkStore *store, Style style, QWidget *parent)
    : QTableView(parent)
    , m_store(store)
    , m_style(style)
    , m_proxy(new QSortFilterProxyModel(this))
{
    m_proxy->setSourceModel(model);
    m_proxy->setFilterCaseSensitivity(Qt::CaseInsensitive);
    m_proxy->setFilterRole(RemoteDesktopsModel::FilterTextRole);
    setModel(m_proxy);

    setAccessibleName(i18nc("@label", "Remote desktops"));
    setShowGrid(false);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setSelectionBehavior(QAbstractItemView::SelectRows);
    setTabKeyNavigation(false);
    verticalHeader()->hide();
    horizontalHeader()->setStretchLastSection(true);

    // Bookmark changes reset the model and invalidate its indexes.
    connect(m_proxy, &QAbstractItemModel::modelAboutToBeReset, this, [this]() {
        m_urlBeforeReset = currentIndex().data(RemoteDesktopsModel::UrlRole).toString();
    });
    connect(m_proxy, &QAbstractItemModel::modelReset, this, [this]() {
        if (!m_urlBeforeReset.isEmpty()) {
            const auto matches =
                m_proxy->match(m_proxy->index(0, RemoteDesktopsModel::Title), RemoteDesktopsModel::UrlRole, m_urlBeforeReset, 1, Qt::MatchExactly);
            if (!matches.isEmpty()) {
                setCurrentIndex(matches.first());
            }
        }
    });

    // Double or single click, per the desktop setting, and Enter
    connect(this, &QAbstractItemView::activated, this, &ConnectionListView::requestConnection);

    if (m_style == Style::Details) {
        setUpDetails();
    } else {
        verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 2);
        horizontalHeader()->hide();
        for (int column = 0; column < m_proxy->columnCount(); ++column) {
            setColumnHidden(column, column != RemoteDesktopsModel::Title);
        }
        sortByColumn(RemoteDesktopsModel::Title, Qt::AscendingOrder);
    }
}

void ConnectionListView::setUpDetails()
{
    setItemDelegate(new ConnectionDelegate(this));
    verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 3);
    setAlternatingRowColors(true);
    setSortingEnabled(true);
    sortByColumn(Settings::connectionListSortColumn(), Qt::SortOrder(Settings::connectionListSortOrder()));
    const QList<int> hiddenColumns = Settings::connectionListHiddenColumns();
    for (int column : hiddenColumns) {
        if (column != RemoteDesktopsModel::Title) {
            hideColumn(column);
        }
    }
    resizeColumnsToContents();

    QHeaderView *header = horizontalHeader();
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
    if (!index.isValid()) {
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

    const QPersistentModelIndex favoriteIndex = index.sibling(index.row(), RemoteDesktopsModel::Favorite);
    QAction *favoriteAction = menu.addAction(QIcon::fromTheme(QStringLiteral("bookmarks")), i18nc("@action:inmenu", "&Favorite"));
    favoriteAction->setCheckable(true);
    favoriteAction->setChecked(favoriteIndex.data(Qt::CheckStateRole).toInt() == Qt::Checked);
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
    } else if (selectedAction == favoriteAction) {
        m_proxy->setData(favoriteIndex, favoriteAction->isChecked() ? Qt::Checked : Qt::Unchecked, Qt::CheckStateRole);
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
    QHeaderView *header = horizontalHeader();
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
                    hidden << i;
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
    Settings::setConnectionListSortColumn(column);
    Settings::setConnectionListSortOrder(order);
    Settings::self()->save();
}
