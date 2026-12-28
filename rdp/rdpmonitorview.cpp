/*
 * SPDX-FileCopyrightText: 2026 Fabio Bas <ctrlaltca@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "rdpmonitorview.h"
#include "rdpconnection.h"
#include "remotecursor.h"

#include <QFocusEvent>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QTouchEvent>
#include <QWheelEvent>

RdpMonitorView::RdpMonitorView(RdpConnection *connection, const QRect &remoteRect, QWidget *parent)
    : QWidget(parent)
    , m_connection(connection)
    , m_remoteRect(remoteRect)
{
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAttribute(Qt::WA_AcceptTouchEvents, true);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);

    setAttribute(Qt::WA_InputMethodEnabled, m_connection->sendsText());
    setInputMethodHints(Qt::ImhSensitiveData | Qt::ImhNoPredictiveText);
    connect(m_connection, &RemoteConnection::framebufferUpdated, this, &RdpMonitorView::onFramebufferUpdated);
    connect(m_connection, &RemoteConnection::cursorChanged, this, &RdpMonitorView::setRemoteCursor);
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
    m_connection->withFramebuffer([this, event](const QImage &framebuffer) {
        const QRect srcRect = m_remoteRect.intersected(framebuffer.rect());
        if (srcRect.isEmpty()) {
            return;
        }

        QPainter painter(this);
        painter.setClipRegion(event->region());
        painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
        painter.drawImage(rect(), framebuffer, srcRect);

        const QRectF cursorRect = remoteCursorRect();
        paintRemoteCursor(painter, m_remoteCursor, cursorRect);
        m_paintedCursorRect = cursorRect.toAlignedRect();
    });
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
    m_connection->syncKeyState();
    QWidget::focusInEvent(event);
}

void RdpMonitorView::focusOutEvent(QFocusEvent *event)
{
    Q_EMIT focusLost();
    QWidget::focusOutEvent(event);
}

void RdpMonitorView::onFramebufferUpdated(const QRegion &region)
{
    update(updatedViewRect(region.boundingRect(), m_remoteRect, size()));
}

void RdpMonitorView::setRemoteCursor(const QCursor &cursor)
{
    const QRect paintedBefore = remoteCursorRect().toAlignedRect();

    m_remoteCursor = cursor;
    updateRemoteCursor();
    update(paintedBefore | remoteCursorRect().toAlignedRect());
}

void RdpMonitorView::refreshCursor()
{
    if (!m_showLocalCursor) {
        if (!m_connection->viewOnly()) {
            updateRemoteCursor();
        }
        update(m_paintedCursorRect | remoteCursorRect().toAlignedRect());
    }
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

qreal RdpMonitorView::cursorScaleForView(qreal viewScale) const
{
    switch (m_connection->hostSettings()->cursorScaleFactor()) {
    case RdpHostSettings::CursorScaleFactor::DoNotScale:
        return 1.0;
    case RdpHostSettings::CursorScaleFactor::Custom:
        return viewScale * (m_connection->hostSettings()->cursorScaleFactorCustom() / 100.0);
    case RdpHostSettings::CursorScaleFactor::Auto:
    default:
        return viewScale;
    }
}

QRectF RdpMonitorView::remoteCursorRect() const
{
    if (m_showLocalCursor || !m_remoteCursorPosition) {
        return {};
    }

    const QSize viewSize = size();
    if (m_remoteRect.isEmpty() || viewSize.isEmpty()) {
        return {};
    }
    const qreal sx = viewSize.width() / static_cast<qreal>(m_remoteRect.width());
    const qreal sy = viewSize.height() / static_cast<qreal>(m_remoteRect.height());
    return remoteCursorRectInView(m_remoteCursor, *m_remoteCursorPosition, m_remoteRect, viewSize, cursorScaleForView(qMin(sx, sy)));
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
    setCursor(scaledRemoteCursor(m_remoteCursor, cursorScaleForView(qMin(sx, sy)), devicePixelRatioF()));
}

bool RdpMonitorView::event(QEvent *event)
{
    switch (event->type()) {
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TouchEnd:
    case QEvent::TouchCancel:
        if (handleTouchEvent(static_cast<QTouchEvent *>(event))) {
            return true;
        }
        break;
    default:
        break;
    }
    return QWidget::event(event);
}

bool RdpMonitorView::handleTouchEvent(QTouchEvent *event)
{
    if (m_connection->viewOnly() || !m_connection->hasTouchChannel()) {
        return false;
    }

    if (event->type() == QEvent::TouchBegin && !hasFocus()) {
        setFocus(Qt::MouseFocusReason);
    }

    Q_EMIT pointerUsed();

    const QSize viewSize = size();
    if (m_remoteRect.isEmpty() || viewSize.isEmpty()) {
        return false;
    }

    const bool canceled = event->type() == QEvent::TouchCancel;
    for (const QEventPoint &point : event->points()) {
        RdpSession::TouchAction action;
        if (canceled) {
            action = RdpSession::TouchAction::End;
        } else {
            switch (point.state()) {
            case QEventPoint::Pressed:
                action = RdpSession::TouchAction::Begin;
                break;
            case QEventPoint::Updated:
                action = RdpSession::TouchAction::Update;
                break;
            case QEventPoint::Released:
                action = RdpSession::TouchAction::End;
                break;
            case QEventPoint::Stationary:
            default:
                continue;
            }
        }

        const QPoint pos = remotePosition(point.position(), m_remoteRect, viewSize).toPoint();
        m_connection->sendTouchEvent(point.id(), action, pos);
    }

    event->accept();
    return true;
}

void RdpMonitorView::forwardInput(QSinglePointEvent *event)
{
    if (auto *mouseEvent = dynamic_cast<QMouseEvent *>(event)) {
        if (m_connection->hasTouchChannel() && mouseEvent->source() != Qt::MouseEventNotSynthesized) {
            return;
        }
    }
    m_connection->sendPointerEvent(event, remotePosition(event->position(), m_remoteRect, size()));
}
