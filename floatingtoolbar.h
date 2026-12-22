/*
    SPDX-FileCopyrightText: 2007-2008 Urs Wolfer <uwolfer@kde.org>
    Parts of this file have been take from okular:
    SPDX-FileCopyrightText: 2004-2005 Enrico Ros <eros.kde@email.it>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef FLOATINGTOOLBAR_H
#define FLOATINGTOOLBAR_H

#include <QPixmap>
#include <QPointer>
#include <QToolBar>

class EdgeGlow;
class QTimer;

/**
 * @short A toolbar widget that slides in from a side.
 *
 * This is a shaped widget that slides in from a side of the 'anchor widget'
 * it's attached to. It can be dragged and docked on {left,top,right,bottom}
 * sides and contains actions. It hides completely when not in use. Its edge glows
 * while the pointer is close; resting the pointer there, swiping in from there, or
 * giving one of its buttons focus shows it.
 */
class FloatingToolBar : public QToolBar
{
    Q_OBJECT
public:
    FloatingToolBar(QWidget *parent, QWidget *anchorWidget);
    ~FloatingToolBar() override;

    enum Side {
        Left = 0,
        Top = 1,
        Right = 2,
        Bottom = 3,
    };
    Q_ENUM(Side)

    void addAction(QAction *action);
    void setSide(Side side);

Q_SIGNALS:
    void orientationChanged(int side);

public Q_SLOTS:
    void setSticky(bool sticky);
    void showAndAnimate();
    void hideAndDestroy();

protected:
    bool event(QEvent *e) override;
    bool eventFilter(QObject *o, QEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;

private:
    enum AnimState {
        Hiding,
        Showing,
        Still,
    };

    bool windowEvent(QEvent *e);
    // rebuild contents and reposition then widget
    void buildToolBar();
    void reposition();
    // compute the visible and hidden positions along current side
    QPoint getInnerPoint() const;
    QPoint getOuterPoint() const;
    // how far @p pos, in the anchor widget, is from the edge along the toolbar
    int distanceFromEdge(const QPoint &pos) const;
    void updateGlow(int distance);

    QWidget *m_anchorWidget = nullptr;
    Side m_anchorSide = Left;
    QWidget *m_offsetPlaceHolder;
    QPointer<EdgeGlow> m_glow;

    QTimer *m_animTimer = nullptr;
    QTimer *m_autoHideTimer = nullptr;
    QTimer *m_revealTimer = nullptr;
    QPoint m_currentPosition;
    QPoint m_endPosition;
    AnimState m_animState = Still;
    bool m_toDelete = false;
    bool m_visible = false;
    bool m_sticky = false;
    qreal m_opacity;

    QPixmap m_backgroundPixmap;

private Q_SLOTS:
    void animate();
    void hide();
};

#endif
