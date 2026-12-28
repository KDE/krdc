/*
 * SPDX-FileCopyrightText: 2026 Fabio Bas <ctrlaltca@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <QCursor>
#include <QPainter>
#include <QPixmap>
#include <QRectF>

#include <cmath>

/**
 * The pixel of the remote desktop, as a whole number, under @p position in a view of @p viewSize
 * that shows @p remoteRect of the remote desktop over its whole area.
 */
inline QPointF remotePosition(const QPointF &position, const QRect &remoteRect, const QSize &viewSize)
{
    // The epsilon stops exact pixel positions rounding down
    return {remoteRect.x() + std::floor(position.x() * remoteRect.width() / viewSize.width() + 1e-6),
            remoteRect.y() + std::floor(position.y() * remoteRect.height() / viewSize.height() + 1e-6)};
}

/**
 * The part of a view of @p viewSize that shows @p updated, when the view shows @p remoteRect of the
 * remote desktop over its whole area.
 */
inline QRect updatedViewRect(const QRect &updated, const QRect &remoteRect, const QSize &viewSize)
{
    const QRect visible = updated.intersected(remoteRect);
    if (visible.isEmpty()) {
        return {};
    }
    const qreal sx = viewSize.width() / static_cast<qreal>(remoteRect.width());
    const qreal sy = viewSize.height() / static_cast<qreal>(remoteRect.height());
    return QRectF{(visible.x() - remoteRect.x()) * sx, (visible.y() - remoteRect.y()) * sy, visible.width() * sx, visible.height() * sy}.toAlignedRect();
}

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
    const bool integerUpscale = pixelScale >= 1.0 && std::abs(pixelScale - std::round(pixelScale)) < 1e-4;
    const Qt::TransformationMode mode = integerUpscale ? Qt::FastTransformation : Qt::SmoothTransformation;
    QPixmap scaledPixmap = (size == pixmap.size()) ? pixmap : pixmap.scaled(size, Qt::IgnoreAspectRatio, mode);
    scaledPixmap.setDevicePixelRatio(dpr);

    const QPoint hotSpot{qRound(cursor.hotSpot().x() * scale), qRound(cursor.hotSpot().y() * scale)};
    return QCursor{scaledPixmap, hotSpot.x(), hotSpot.y()};
}

/**
 * Where a view of @p viewSize that shows @p remoteRect of the remote desktop
 * over its whole area paints the remote cursor when it is at @p position.
 *
 * The position, the rectangle and the cursor's image are in remote pixels.
 * This is how remotePosition() maps the local cursor to the remote one,
 * the other way around, so the painted cursor sits where a click would
 * land. The rectangle is outside the view when the cursor is on a part of the
 * desktop that it does not show.
 */
inline QRectF remoteCursorRectInView(const QCursor &cursor, QPoint position, const QRect &remoteRect, const QSize &viewSize, qreal cursorScale = 0.0)
{
    const QPixmap pixmap = cursor.pixmap();
    if (pixmap.isNull() || remoteRect.isEmpty() || viewSize.isEmpty()) {
        return {};
    }

    const qreal sx = viewSize.width() / static_cast<qreal>(remoteRect.width());
    const qreal sy = viewSize.height() / static_cast<qreal>(remoteRect.height());
    const qreal scale = cursorScale > 0.0 ? cursorScale : qMin(sx, sy);
    const QPointF local{(position.x() - remoteRect.x()) * sx, (position.y() - remoteRect.y()) * sy};
    return QRectF{local - QPointF(cursor.hotSpot()) * scale, pixmap.deviceIndependentSize() * scale};
}

/** Paints @p cursor over @p rect, see remoteCursorRectInView(). */
inline void paintRemoteCursor(QPainter &painter, const QCursor &cursor, const QRectF &rect)
{
    if (!rect.isEmpty()) {
        const QPixmap pixmap = cursor.pixmap();
        if (pixmap.isNull()) {
            return;
        }
        const qreal dpr = painter.device() ? painter.device()->devicePixelRatioF() : 1.0;
        const qreal pixelScale = (rect.width() * dpr) / pixmap.width();
        const bool integerUpscale = pixelScale >= 1.0 && std::abs(pixelScale - std::round(pixelScale)) < 1e-4;
        painter.setRenderHint(QPainter::SmoothPixmapTransform, !integerUpscale);
        painter.drawPixmap(rect, pixmap, QRectF(pixmap.rect()));
    }
}
