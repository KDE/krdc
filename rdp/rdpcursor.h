/*
 * SPDX-FileCopyrightText: 2026 Fabio Bas <ctrlaltca@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <QCursor>
#include <QPixmap>

inline QCursor scaledRemoteCursor(const QCursor &cursor, qreal scale, qreal devicePixelRatio = 1.0)
{
    const QPixmap pixmap = cursor.pixmap();
    if (pixmap.isNull() || scale <= 0.0) {
        return cursor;
    }

    const qreal dpr = devicePixelRatio > 0.0 ? devicePixelRatio : 1.0;
    if (qFuzzyCompare(scale, 1.0) && qFuzzyCompare(dpr, pixmap.devicePixelRatio())) {
        return cursor;
    }

    const qreal pixelScale = scale * dpr;
    const QSize size{qMax(1, qRound(pixmap.width() * pixelScale)), qMax(1, qRound(pixmap.height() * pixelScale))};
    QPixmap scaledPixmap = (size == pixmap.size()) ? pixmap : pixmap.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    scaledPixmap.setDevicePixelRatio(dpr);

    const QPoint hotSpot{qRound(cursor.hotSpot().x() * scale), qRound(cursor.hotSpot().y() * scale)};
    return QCursor{scaledPixmap, hotSpot.x(), hotSpot.y()};
}
