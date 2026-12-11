/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef ZOOMSLIDERACTION_H
#define ZOOMSLIDERACTION_H

#include <QList>
#include <QWidgetAction>

/**
 * A zoom slider for menus, with Zoom Out and Zoom In buttons at its ends.
 * Left, Right and the mouse wheel trigger Zoom Out and Zoom In.
 */
class ZoomSliderAction : public QWidgetAction
{
    Q_OBJECT

public:
    // @p levels are the steps of Zoom Out and Zoom In, in increasing order
    ZoomSliderAction(QAction *zoomOutAction, QAction *zoomInAction, const QList<qreal> &levels, QObject *parent);

    // Shows @p zoom without emitting zoomRequested()
    void setZoom(qreal zoom);

Q_SIGNALS:
    // @p final is false while the slider is dragged
    void zoomRequested(qreal zoom, bool final);

protected:
    QWidget *createWidget(QWidget *parent) override;

private:
    QAction *m_zoomOutAction;
    QAction *m_zoomInAction;
    QList<qreal> m_levels;
    qreal m_zoom = 1.0;
    bool m_dragged = false; // the zoom changed since the slider was pressed
};

#endif
