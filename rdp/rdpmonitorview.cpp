/*
 * SPDX-FileCopyrightText: 2026 Fabio Bas <ctrlaltca@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "rdpmonitorview.h"
#include "rdpcursor.h"

#include <QFocusEvent>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>

#include "rdpsession.h"

RdpMonitorView::RdpMonitorView(RdpSession *session, const QRect &remoteRect, QWidget *parent)
    : QWidget(parent)
    , m_session(session)
    , m_remoteRect(remoteRect)
{
    setAttribute(Qt::WA_OpaquePaintEvent);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);

    if (m_session) {
        setAttribute(Qt::WA_InputMethodEnabled, m_session->sendsText());
        setInputMethodHints(Qt::ImhSensitiveData | Qt::ImhNoPredictiveText);
        connect(m_session, &RdpSession::rectangleUpdated, this, &RdpMonitorView::onRectangleUpdated);
        connect(m_session, &RdpSession::cursorChanged, this, &RdpMonitorView::setRemoteCursor);
    }
}

void RdpMonitorView::showLocalCursor(bool show)
{
    const QRect paintedBefore = remoteCursorRect().toAlignedRect();

    m_showLocalCursor = show;
    updateRemoteCursor();
    update(paintedBefore | remoteCursorRect().toAlignedRect());
}

void RdpMonitorView::paintEvent(QPaintEvent *event)
{
    if (!m_session) {
        return;
    }

    const QImage *buffer = m_session->videoBuffer();
    if (!buffer || buffer->isNull()) {
        return;
    }

    QPainter painter(this);
    painter.setClipRegion(event->region());
    painter.setRenderHint(QPainter::SmoothPixmapTransform, false);

    const QRect srcRect = m_remoteRect.intersected(QRect(QPoint(0, 0), buffer->size()));
    if (srcRect.isEmpty()) {
        return;
    }

    const QRect dstRect = rect();
    painter.drawImage(dstRect, *buffer, srcRect);

    if (const QRectF cursorRect = remoteCursorRect(); !cursorRect.isEmpty()) {
        const QPixmap pixmap = m_remoteCursor.pixmap();
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawPixmap(cursorRect, pixmap, QRectF(pixmap.rect()));
    }
}

void RdpMonitorView::keyPressEvent(QKeyEvent *event)
{
    Q_EMIT keyEventReceived(event);
    event->accept();
}

void RdpMonitorView::keyReleaseEvent(QKeyEvent *event)
{
    Q_EMIT keyEventReceived(event);
    event->accept();
}

void RdpMonitorView::inputMethodEvent(QInputMethodEvent *event)
{
    Q_EMIT inputMethodEventReceived(event);
}

void RdpMonitorView::mousePressEvent(QMouseEvent *event)
{
    setFocus(Qt::MouseFocusReason);
    Q_EMIT pointerUsed();
    forwardInput(event);
}

void RdpMonitorView::mouseReleaseEvent(QMouseEvent *event)
{
    Q_EMIT pointerUsed();
    forwardInput(event);
}

void RdpMonitorView::mouseMoveEvent(QMouseEvent *event)
{
    Q_EMIT pointerUsed();
    forwardInput(event);
}

void RdpMonitorView::wheelEvent(QWheelEvent *event)
{
    Q_EMIT pointerUsed();
    forwardInput(event);
}

void RdpMonitorView::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    updateRemoteCursor();
}

void RdpMonitorView::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::DevicePixelRatioChange) {
        updateRemoteCursor();
    }
}

void RdpMonitorView::focusInEvent(QFocusEvent *event)
{
    if (m_session) {
        m_session->syncKeyState();
    }
    QWidget::focusInEvent(event);
}

void RdpMonitorView::focusOutEvent(QFocusEvent *event)
{
    Q_EMIT focusLost();
    QWidget::focusOutEvent(event);
}

void RdpMonitorView::onRectangleUpdated(const QRect &remoteUpdate, const QSize &remoteSize)
{
    Q_UNUSED(remoteSize);

    const QRect intersect = remoteUpdate.intersected(m_remoteRect);
    if (intersect.isEmpty()) {
        return;
    }

    const qreal sx = width() / static_cast<qreal>(m_remoteRect.width());
    const qreal sy = height() / static_cast<qreal>(m_remoteRect.height());

    const QRectF localUpdate{(intersect.x() - m_remoteRect.x()) * sx, (intersect.y() - m_remoteRect.y()) * sy, intersect.width() * sx, intersect.height() * sy};
    update(localUpdate.toAlignedRect());
}

void RdpMonitorView::setRemoteCursor(const QCursor &cursor)
{
    const QRect paintedBefore = remoteCursorRect().toAlignedRect();

    m_remoteCursor = cursor;
    updateRemoteCursor();
    update(paintedBefore | remoteCursorRect().toAlignedRect());
}

void RdpMonitorView::setRemoteCursorPosition(std::optional<QPoint> position)
{
    if (m_remoteCursorPosition == position) {
        return;
    }

    const QRect paintedBefore = remoteCursorRect().toAlignedRect();
    const bool painted = m_remoteCursorPosition.has_value();
    m_remoteCursorPosition = position;

    if (painted != position.has_value()) {
        // The local cursor makes way for the painted one, or takes over again
        updateRemoteCursor();
    }
    // Where the cursor was and where it is now, not the whole view
    update(paintedBefore | remoteCursorRect().toAlignedRect());
}

QRectF RdpMonitorView::remoteCursorRect() const
{
    if (m_showLocalCursor || !m_remoteCursorPosition) {
        return {};
    }

    return remoteCursorRectInView(m_remoteCursor, *m_remoteCursorPosition, m_remoteRect, size());
}

void RdpMonitorView::updateRemoteCursor()
{
    if (m_showLocalCursor) {
        setCursor(Qt::ArrowCursor);
        return;
    }

    // The cursor is painted where the server says it is, see paintEvent(). A
    // cursor that is no image can't be, it stays on the local cursor.
    if (m_remoteCursorPosition && !m_remoteCursor.pixmap().isNull()) {
        setCursor(Qt::BlankCursor);
        return;
    }

    const qreal sx = width() / static_cast<qreal>(m_remoteRect.width());
    const qreal sy = height() / static_cast<qreal>(m_remoteRect.height());
    setCursor(scaledRemoteCursor(m_remoteCursor, qMin(sx, sy), devicePixelRatioF()));
}

void RdpMonitorView::forwardInput(QEvent *event)
{
    if (!m_session) {
        return;
    }

    m_session->sendEvent(event, this, m_remoteRect);
}
