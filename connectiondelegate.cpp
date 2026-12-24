/*
    SPDX-FileCopyrightText: 2009 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "connectiondelegate.h"
#include "remotedesktopsmodel.h"

#include <KIconLoader>
#include <KLocalizedString>

#include <QApplication>
#include <QDateTime>
#include <QIcon>
#include <QMetaType>
#include <QMouseEvent>
#include <QStyle>

ConnectionDelegate::ConnectionDelegate(QObject *parent)
    : QStyledItemDelegate(parent)
{
}

QString ConnectionDelegate::displayText(const QVariant &value, const QLocale &locale) const
{
    if (value.typeId() == QMetaType::QDateTime) {
        QDateTime lastConnected = QDateTime(value.toDateTime());
        if (lastConnected.isNull()) {
            return QString(); // never connected
        }
        QDateTime currentTime = QDateTime::currentDateTimeUtc();

        int daysAgo = lastConnected.daysTo(currentTime);
        if (daysAgo <= 1 && lastConnected.secsTo(currentTime) < 86400) {
            int minutesAgo = lastConnected.secsTo(currentTime) / 60;
            int hoursAgo = minutesAgo / 60;
            if (hoursAgo < 1) {
                if (minutesAgo < 1) {
                    return i18n("Less than a minute ago");
                }
                return i18np("A minute ago", "%1 minutes ago", minutesAgo);
            }
            return i18np("An hour ago", "%1 hours ago", hoursAgo);
        }
        if (daysAgo < 30) {
            return i18np("Yesterday", "%1 days ago", daysAgo);
        }
        if (daysAgo < 365) {
            return i18np("Over a month ago", "%1 months ago", daysAgo / 30);
        }
        return i18np("A year ago", "%1 years ago", daysAgo / 365);
    }
    // These aren't the strings you're looking for, move along.
    return QStyledItemDelegate::displayText(value, locale);
}

void ConnectionDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    const QVariant value = index.data(Qt::CheckStateRole);
    if (index.column() == RemoteDesktopsModel::Bookmark && value.isValid()) {
        Qt::CheckState checkState = static_cast<Qt::CheckState>(value.toInt());
        QIcon icon = QIcon::fromTheme(checkState == Qt::Checked ? QStringLiteral("bookmarks-bookmarked") : QStringLiteral("bookmarks"));
        QIcon::Mode mode = (checkState == Qt::Checked) ? QIcon::Active : QIcon::Disabled;
        // Show the selection like the other columns
        QStyle *style = option.widget ? option.widget->style() : QApplication::style();
        style->drawPrimitive(QStyle::PE_PanelItemViewItem, &option, painter, option.widget);
        icon.paint(painter, option.rect, option.decorationAlignment, mode);
    } else {
        QStyledItemDelegate::paint(painter, option, index);
    }
}

QSize ConnectionDelegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    if (index.column() == RemoteDesktopsModel::Bookmark) {
        return QSize(KIconLoader::SizeSmall, KIconLoader::SizeSmall);
    }
    return QStyledItemDelegate::sizeHint(option, index);
}

bool ConnectionDelegate::editorEvent(QEvent *event, QAbstractItemModel *model, const QStyleOptionViewItem &option, const QModelIndex &index)
{
    const bool isClick =
        event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease || event->type() == QEvent::MouseButtonDblClick;
    if (index.column() != RemoteDesktopsModel::Bookmark || !index.flags().testFlag(Qt::ItemIsUserCheckable) || !isClick
        || static_cast<QMouseEvent *>(event)->button() != Qt::LeftButton) {
        return QStyledItemDelegate::editorEvent(event, model, option, index);
    }
    // The base class only takes clicks where a checkbox would be, which is not where the icon is
    if (event->type() == QEvent::MouseButtonRelease) {
        const bool checked = index.data(Qt::CheckStateRole).toInt() == Qt::Checked;
        model->setData(index, checked ? Qt::Unchecked : Qt::Checked, Qt::CheckStateRole);
    }
    return true;
}
