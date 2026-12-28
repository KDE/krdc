/*
 * SPDX-FileCopyrightText: 2026 Fabio Bas <ctrlaltca@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <QCursor>
#include <QPoint>
#include <QWidget>

#include <optional>

class RdpConnection;
class QFocusEvent;
class QInputMethodEvent;
class QKeyEvent;
class QResizeEvent;
class QSinglePointEvent;
class QTouchEvent;

class RdpMonitorView : public QWidget
{
    Q_OBJECT

public:
    RdpMonitorView(RdpConnection *connection, const QRect &remoteRect, QWidget *parent = nullptr);

    void showLocalCursor(bool show);
    void setRemoteCursor(const QCursor &cursor);
    void refreshCursor();

    /**
     * Where the remote cursor is painted, in remote pixels, or nothing while
     * the local cursor has its shape. The RdpView that owns this view decides
     * which, for all of its monitors at once.
     */
    void setRemoteCursorPosition(std::optional<QPoint> position);

Q_SIGNALS:
    /// The pointer was moved or used in this view
    void pointerUsed();
    void keyEventReceived(QKeyEvent *event);
    void inputMethodEventReceived(QInputMethodEvent *event);
    void focusLost();

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    void onFramebufferUpdated(const QRegion &region);
    void forwardInput(QSinglePointEvent *event);
    bool handleTouchEvent(QTouchEvent *event);
    void updateRemoteCursor();
    QRectF remoteCursorRect() const;
    qreal cursorScaleForView(qreal viewScale) const;

    RdpConnection *m_connection;
    QRect m_remoteRect;
    QCursor m_remoteCursor;
    std::optional<QPoint> m_remoteCursorPosition;
    QRect m_paintedCursorRect;
    bool m_showLocalCursor = false;
};
