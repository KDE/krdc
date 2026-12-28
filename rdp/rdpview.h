/*
    SPDX-FileCopyrightText: 2002 Arend van Beelen jr. <arend@auton.nl>
    SPDX-FileCopyrightText: 2007 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2023 Arjen Hiemstra <ahiemstra@heimr.nl>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef RDPVIEW_H
#define RDPVIEW_H

#include "remoteview.h"

#include <QCursor>
#include <QHash>
#include <QPoint>
#include <QPointer>
#include <QRectF>

#include <optional>

class KNotification;
class QTouchEvent;
class RdpConnection;

class RdpView : public RemoteView
{
    Q_OBJECT

public:
    explicit RdpView(RdpConnection *connection, QWidget *parent = nullptr);
    ~RdpView() override;

    QSize sizeHint() const override;

    void showLocalCursor(LocalCursorState state) override;
    bool scaling() const override;
    void enableScaling(bool scale) override;
    qreal currentZoom() const override;
    void switchFullscreen(bool on) override;
    void setFullscreenMinimized(bool minimized) override;
    void scaleResize(int w, int h) override;
    void updateConfiguration() override;

    QPixmap takeScreenshot() override;

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

    void handleWheelEvent(QWheelEvent *event) override;
    void handleMouseEvent(QMouseEvent *event) override;
    bool handleTouchEvent(QTouchEvent *event);
    void handleDevicePixelRatioChange() override;
    void handleFramebufferResized() override;
    void handleFramebufferUpdated(const QRegion &region) override;
    void setRemoteCursor(const QCursor &cursor) override;
    bool hasInputFocus() const override;

private:
    // The part of the remote desktop this view shows: all of it, or the primary monitor when each
    // monitor has a window of its own
    QRect remoteRect() const;

    void handleSessionStarted();
    void confirmCertificate(const QString &title, const QString &question, const QString &details);
    void askForGatewayConsent(const QString &message);
    void showGatewayMessage(const QString &message);

    void setRemoteCursorPosition(QPoint position);
    void updateRemoteCursor();
    void localPointerUsed();
    QRectF remoteCursorRect() const;
    qreal cursorScaleForView(qreal viewScale) const;

    void createMonitorWindows();
    void destroyMonitorWindows();
    void updateMonitorViewCursors();
    void restoreMonitorWindowsIfNeeded();
    void showMonitorWindowFullScreen(QWidget *window);
    QRect primaryMonitorRect() const;

    RdpConnection *const m_rdpConnection;
    QPointer<KNotification> m_gatewayNotification;

    QCursor m_remoteCursor;
    std::optional<QPoint> m_remoteCursorPosition;
    QRect m_paintedCursorRect;

    QList<QWidget *> m_monitorWindows;
    QHash<QWidget *, QPointer<QScreen>> m_monitorScreens;
    QPointer<QScreen> m_primaryScreen;
    QRect m_fullscreenMonitorRect;
    bool m_monitorWindowsMinimized = false;
};

#endif
