/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef VNCVIEW_H
#define VNCVIEW_H

#include "remoteview.h"

#include <QCursor>
#include <QTimer>

#include <optional>

class VncConnection;

class VncView : public RemoteView
{
    Q_OBJECT

public:
    explicit VncView(VncConnection *connection, QWidget *parent = nullptr);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

    void showLocalCursor(LocalCursorState state) override;
    void updateConfiguration() override;
    void scaleResize(int w, int h) override;

protected:
    void showEvent(QShowEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void handleMouseEvent(QMouseEvent *event) override;
    void handleWheelEvent(QWheelEvent *event) override;
    void handleDevicePixelRatioChange() override;
    void handleFramebufferResized() override;
    bool windowFollowsFramebuffer() const override;
    void setRemoteCursor(const QCursor &cursor) override;

private:
    void requestDesktopSize();
    void updateCursor();
    void setRemoteCursorPosition(std::optional<QPoint> position);
    QRectF remoteCursorRect() const;

    VncConnection *const m_vncConnection;
    QTimer m_desktopResizeTimer;
    QCursor m_remoteCursor{Qt::BlankCursor}; // a server that doesn't send the shape draws the cursor itself
    std::optional<QPoint> m_remoteCursorPosition; // where the cursor is painted, until the pointer is used here
};

#endif
