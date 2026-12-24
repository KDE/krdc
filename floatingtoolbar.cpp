/*
    SPDX-FileCopyrightText: 2007-2008 Urs Wolfer <uwolfer@kde.org>
    Parts of this file have been take from okular:
    SPDX-FileCopyrightText: 2004-2005 Enrico Ros <eros.kde@email.it>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "floatingtoolbar.h"
#include "krdc_debug.h"

#include <KLocalizedString>

#include <QActionGroup>
#include <QApplication>
#include <QBitmap>
#include <QContextMenuEvent>
#include <QCursor>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QStyle>
#include <QTimer>
#include <QWindow>

static constexpr int actionIconSize = 22;
static constexpr int toolBarRBMargin = 2;
static constexpr double toolBarOpacity = 0.8;
// Resting the pointer this close to the edge shows the hidden toolbar; the delay leaves the top of
// the remote desktop usable.
static constexpr int revealEdgeWidth = 6;
static constexpr int revealDelay = 300;
// How close the pointer has to be for the glow, and how far the glow reaches from the edge
static constexpr int glowDistance = 120;
static constexpr int glowDepth = 24;
static constexpr int autoHideTimeout = 500;
static constexpr int initialAutoHideTimeout = 2000;

/**
 * A glow at the edge of the screen where the hidden toolbar is, which gets stronger as the pointer gets closer.
 */
class EdgeGlow : public QWidget
{
    Q_OBJECT

public:
    explicit EdgeGlow(QWidget *parent)
        : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        hide();
    }

    /** Shows the glow along @p bar, where the toolbar would be. @p strength is from 0, hidden, to 1. */
    void glow(FloatingToolBar::Side side, const QRect &bar, qreal strength)
    {
        m_side = side;
        m_strength = strength;
        QRect area = bar & parentWidget()->rect();
        switch (side) {
        case FloatingToolBar::Left:
            area.setWidth(glowDepth);
            break;
        case FloatingToolBar::Top:
            area.setHeight(glowDepth);
            break;
        case FloatingToolBar::Right:
            area.setLeft(area.right() - glowDepth + 1);
            break;
        case FloatingToolBar::Bottom:
            area.setTop(area.bottom() - glowDepth + 1);
            break;
        }
        setGeometry(area);
        setVisible(strength > 0);
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const bool vertical = m_side == FloatingToolBar::Left || m_side == FloatingToolBar::Right;
        QPainter p(this);
        p.setOpacity(m_strength);
        p.translate(m_side == FloatingToolBar::Right ? width() : (vertical ? 0 : width() / 2.0),
                    m_side == FloatingToolBar::Bottom ? height() : (vertical ? height() / 2.0 : 0));

        // Half an ellipse around the middle of the edge
        const auto paintGlow = [&](QColor color, qreal alpha, qreal depth) {
            QRadialGradient gradient(0, 0, 1);
            color.setAlphaF(alpha);
            gradient.setColorAt(0, color);
            color.setAlphaF(alpha / 3);
            gradient.setColorAt(0.5, color);
            color.setAlphaF(0);
            gradient.setColorAt(1, color);
            p.save();
            p.scale(vertical ? depth : width() / 2.0, vertical ? height() / 2.0 : depth);
            p.fillRect(QRectF(-1, -1, 2, 2), gradient);
            p.restore();
        };
        paintGlow(palette().color(QPalette::Active, QPalette::Highlight), 0.8, glowDepth);
        // Stands out when the remote desktop has the same color
        paintGlow(Qt::white, 0.7, glowDepth / 3.0);
    }

private:
    FloatingToolBar::Side m_side = FloatingToolBar::Top;
    qreal m_strength = 0;
};

FloatingToolBar::FloatingToolBar(QWidget *parent, QWidget *anchorWidget)
    : QToolBar(parent)
    , m_offsetPlaceHolder(new QWidget(this))
    , m_opacity(toolBarOpacity)
{
    addWidget(m_offsetPlaceHolder);

    setMouseTracking(true);
    setIconSize(QSize(actionIconSize, actionIconSize));
    m_anchorWidget = anchorWidget;
    m_glow = new EdgeGlow(anchorWidget);

    m_animTimer = new QTimer(this);
    connect(m_animTimer, &QTimer::timeout, this, &FloatingToolBar::animate);

    m_autoHideTimer = new QTimer(this);
    m_autoHideTimer->setSingleShot(true);
    connect(m_autoHideTimer, &QTimer::timeout, this, &FloatingToolBar::hide);

    m_revealTimer = new QTimer(this);
    m_revealTimer->setSingleShot(true);
    connect(m_revealTimer, &QTimer::timeout, this, &FloatingToolBar::showAndAnimate);

    connect(qApp, &QApplication::focusChanged, this, [this](QWidget *previous, QWidget *current) {
        if (isAncestorOf(current)) {
            if (!m_visible || m_animState == Hiding) {
                showAndAnimate();
            }
            m_autoHideTimer->stop();
        } else if (isAncestorOf(previous) && !m_sticky) {
            m_autoHideTimer->start(autoHideTimeout);
        }
    });

    m_anchorWidget->installEventFilter(this);
    // Sees the pointer wherever it is, also over widgets that do not track it
    if (QWindow *window = m_anchorWidget->window()->windowHandle()) {
        window->installEventFilter(this);
    }
}

FloatingToolBar::~FloatingToolBar()
{
    disconnect(qApp, &QApplication::focusChanged, this, nullptr);
    delete m_glow;
}

void FloatingToolBar::addAction(QAction *action)
{
    QToolBar::addAction(action);

    // rebuild toolbar shape and contents only if the toolbar is already visible,
    // otherwise it will be done in showAndAnimate()
    if (isVisible()) {
        reposition();
    }
}

void FloatingToolBar::setSide(Side side)
{
    if (m_anchorSide == side) {
        return;
    }
    m_anchorSide = side;

    if (isVisible()) {
        reposition();
    }
    Q_EMIT orientationChanged(side);
}

void FloatingToolBar::setSticky(bool sticky)
{
    m_sticky = sticky;

    if (sticky) {
        m_autoHideTimer->stop();
    } else {
        m_autoHideTimer->start(autoHideTimeout);
    }
}

void FloatingToolBar::showAndAnimate()
{
    if (m_animState == Showing) {
        return;
    }

    m_animState = Showing;

    show();

    reposition();
    m_revealTimer->stop();
    m_glow->hide();
    m_animTimer->start(20);

    if (!m_sticky) {
        m_autoHideTimer->start(initialAutoHideTimeout);
    }
}

void FloatingToolBar::hideAndDestroy()
{
    if (m_animState == Hiding) {
        return;
    }

    m_animState = Hiding;
    m_toDelete = true;
    m_endPosition = getOuterPoint();
    m_animTimer->start(20);
}

void FloatingToolBar::hide()
{
    if (m_sticky || isAncestorOf(QApplication::focusWidget())) {
        return;
    }
    // Not underMouse(): it stays set after a popup opened from this toolbar closes elsewhere.
    // Check again, as there is no leave event if the pointer has not moved since the toolbar slid under it.
    if (rect().contains(mapFromGlobal(QCursor::pos()))) {
        m_autoHideTimer->start(autoHideTimeout);
        return;
    }

    // Delay the hide() while a popup is open, such as a toolbar button's menu
    if (QApplication::activePopupWidget()) {
        m_autoHideTimer->start(autoHideTimeout);
        return;
    }

    // or a window parented to this toolbar
    const auto topLevels = QApplication::topLevelWidgets();
    for (QWidget *w : topLevels) {
        if (w != this && w->isVisible() && w->parentWidget() && isAncestorOf(w->parentWidget())) {
            m_autoHideTimer->start(autoHideTimeout);
            return;
        }
    }

    if (m_visible) {
        m_animState = Hiding;
        m_endPosition = getOuterPoint();
        m_animTimer->start(20);
    }
}

bool FloatingToolBar::event(QEvent *e)
{
    switch (e->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::MouseMove:
    case QEvent::MouseButtonRelease:
        return QWidget::event(e);
    default:
        return QToolBar::event(e);
    }
}

bool FloatingToolBar::eventFilter(QObject *obj, QEvent *e)
{
    if (obj == m_anchorWidget && e->type() == QEvent::Resize) {
        // showAndAnimate() ignores calls while already showing, which would drop a
        // resize that arrives mid-animation and leave the bar placed for the old size
        if (m_animState == Showing) {
            reposition();
        } else {
            showAndAnimate();
        }
        return true;
    }

    if (obj == m_anchorWidget->window()->windowHandle()) {
        return windowEvent(e);
    }

    return QToolBar::eventFilter(obj, e);
}

bool FloatingToolBar::windowEvent(QEvent *e)
{
    if (m_visible || m_animState == Showing) {
        return false;
    }

    switch (e->type()) {
    case QEvent::Enter:
    case QEvent::MouseMove:
    case QEvent::MouseButtonPress: {
        const auto *pointerEvent = static_cast<QSinglePointEvent *>(e);
        const QPoint pos = m_anchorWidget->mapFromGlobal(pointerEvent->globalPosition().toPoint());
        const int distance = distanceFromEdge(pos);
        const bool atEdge = distance < revealEdgeWidth;

        // A finger cannot hover, so swiping in from the edge shows the toolbar
        if (atEdge && e->type() == QEvent::MouseButtonPress && pointerEvent->deviceType() == QInputDevice::DeviceType::TouchScreen) {
            showAndAnimate();
            return true;
        }
        // Not while clicking or dragging something there
        if (pointerEvent->buttons() != Qt::NoButton) {
            m_revealTimer->stop();
            break;
        }
        updateGlow(distance);
        if (!atEdge) {
            m_revealTimer->stop();
        } else if (!m_revealTimer->isActive()) {
            m_revealTimer->start(revealDelay);
        }
        break;
    }
    case QEvent::Leave:
        m_revealTimer->stop();
        m_glow->hide();
        break;
    default:
        break;
    }
    return false;
}

void FloatingToolBar::contextMenuEvent(QContextMenuEvent *event)
{
    QMenu menu(this);
    auto *positionMenu = menu.addMenu(i18nc("@title:menu", "Move Toolbar"));
    auto *sideActions = new QActionGroup(positionMenu);
    const auto addPosition = [this, positionMenu, sideActions](const QString &text, Side side) {
        auto *action = positionMenu->addAction(text, this, [this, side]() {
            setSide(side);
        });
        sideActions->addAction(action);
        action->setCheckable(true);
        action->setChecked(m_anchorSide == side);
    };
    addPosition(i18nc("@action:inmenu", "&Top"), Top);
    addPosition(i18nc("@action:inmenu", "&Bottom"), Bottom);
    addPosition(i18nc("@action:inmenu", "&Left"), Left);
    addPosition(i18nc("@action:inmenu", "&Right"), Right);
    const QWidget *focus = QApplication::focusWidget();
    const QPoint pos = event->reason() == QContextMenuEvent::Keyboard && isAncestorOf(focus) ? focus->mapToGlobal(focus->rect().center()) : event->globalPos();
    menu.exec(pos);
    event->accept();
}

void FloatingToolBar::paintEvent(QPaintEvent *e)
{
    QToolBar::paintEvent(e);

    QPainter p(this);
    p.setOpacity(m_opacity);
    p.drawImage(e->rect().topLeft(), m_backgroundPixmap.toImage(), e->rect());
}

void FloatingToolBar::mousePressEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton) {
        setCursor(Qt::SizeAllCursor);
    }

    QToolBar::mousePressEvent(e);
}

void FloatingToolBar::mouseMoveEvent(QMouseEvent *e)
{
    // still sliding in
    if (!m_visible) {
        return;
    }

    if ((QApplication::mouseButtons() & Qt::LeftButton) != Qt::LeftButton) {
        return;
    }

    // compute the nearest side to attach the widget to
    const QPoint parentPos = mapToParent(e->pos());
    const float nX = (float)parentPos.x() / (float)m_anchorWidget->width();
    const float nY = (float)parentPos.y() / (float)m_anchorWidget->height();
    if (nX > 0.3 && nX < 0.7 && nY > 0.3 && nY < 0.7) {
        return;
    }
    bool LT = nX < (1.0 - nY);
    bool LB = nX < (nY);
    Side side = LT ? (LB ? Left : Top) : (LB ? Bottom : Right);

    if (side != m_anchorSide) {
        setSide(side);
        QToolBar::mouseMoveEvent(e);
    }
}

void FloatingToolBar::enterEvent(QEnterEvent *e)
{
    // Stop the autohide timer while the mouse is inside
    m_autoHideTimer->stop();

    if (m_animState == Hiding) {
        showAndAnimate();
    }
    QToolBar::enterEvent(e);
}

void FloatingToolBar::leaveEvent(QEvent *e)
{
    if (!m_sticky) {
        m_autoHideTimer->start(autoHideTimeout);
    }
    QToolBar::leaveEvent(e);
}

void FloatingToolBar::mouseReleaseEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton) {
        setCursor(Qt::ArrowCursor);
    }

    QToolBar::mouseReleaseEvent(e);
}

void FloatingToolBar::wheelEvent(QWheelEvent *e)
{
    e->accept();

    const qreal diff = e->angleDelta().y() / 100.0 / 15.0;
    //    qCDebug(KRDC) << diff;
    if (((m_opacity <= 1) && (diff > 0)) || ((m_opacity >= 0) && (diff < 0))) {
        m_opacity += diff;
    }

    update();

    QToolBar::wheelEvent(e);
}

void FloatingToolBar::buildToolBar()
{
    const bool prevUpdates = updatesEnabled();
    setUpdatesEnabled(false);

    // 1. init numbers we are going to use
    const bool topLeft = m_anchorSide == FloatingToolBar::Left || m_anchorSide == FloatingToolBar::Top;
    const bool vertical = m_anchorSide == FloatingToolBar::Left || m_anchorSide == FloatingToolBar::Right;

    if (vertical) {
        m_offsetPlaceHolder->setFixedSize(1, 7);
        setOrientation(Qt::Vertical);
    } else {
        m_offsetPlaceHolder->setFixedSize(7, 1);
        setOrientation(Qt::Horizontal);
    }

    // 2. compute widget size
    const int myWidth = sizeHint().width() - 1;
    const int myHeight = sizeHint().height() - 1;

    // 3. resize pixmap, mask and widget
    QBitmap mask(myWidth + 1, myHeight + 1);
    m_backgroundPixmap = QPixmap(myWidth + 1, myHeight + 1);
    m_backgroundPixmap.fill(Qt::transparent);

    resize(myWidth + 1, myHeight + 1);

    // 4. create and set transparency mask
    QPainter maskPainter(&mask);
    mask.fill(Qt::white);
    maskPainter.setBrush(Qt::black);
    if (vertical) {
        maskPainter.drawRoundedRect(topLeft ? -10 : 0, 0, myWidth + 10, myHeight, 2000.0 / (myWidth + 10), 2000.0 / myHeight, Qt::RelativeSize);
    } else {
        maskPainter.drawRoundedRect(0, topLeft ? -10 : 0, myWidth, myHeight + 10, 2000.0 / myWidth, 2000.0 / (myHeight + 10), Qt::RelativeSize);
    }
    maskPainter.end();
    setMask(mask);

    // 5. draw background
    QPainter bufferPainter(&m_backgroundPixmap);
    bufferPainter.translate(0.5, 0.5);
    QPalette pal = palette();
    // 5.1. draw horizontal/vertical gradient
    QLinearGradient grad;
    switch (m_anchorSide) {
    case FloatingToolBar::Left:
        grad = QLinearGradient(0, 1, myWidth + 1, 1);
        break;
    case FloatingToolBar::Right:
        grad = QLinearGradient(myWidth + 1, 1, 0, 1);
        break;
    case FloatingToolBar::Top:
        grad = QLinearGradient(1, 0, 1, myHeight + 1);
        break;
    case FloatingToolBar::Bottom:
        grad = QLinearGradient(1, myHeight + 1, 0, 1);
        break;
    }
    grad.setColorAt(0, pal.color(QPalette::Active, QPalette::Button));
    grad.setColorAt(1, pal.color(QPalette::Active, QPalette::Light));
    bufferPainter.setBrush(QBrush(grad));
    // 5.2. draw rounded border
    bufferPainter.setPen(pal.color(QPalette::Active, QPalette::Dark).lighter(40));
    bufferPainter.setRenderHints(QPainter::Antialiasing);
    if (vertical) {
        bufferPainter.drawRoundedRect(topLeft ? -10 : 0, 0, myWidth + 10, myHeight, 2000.0 / (myWidth + 10), 2000.0 / myHeight, Qt::RelativeSize);
    } else {
        bufferPainter.drawRoundedRect(0, topLeft ? -10 : 0, myWidth, myHeight + 10, 2000.0 / myWidth, 2000.0 / (myHeight + 10), Qt::RelativeSize);
    }
    // 5.3. draw handle
    bufferPainter.translate(-0.5, -0.5);
    bufferPainter.setPen(pal.color(QPalette::Active, QPalette::Mid));
    if (vertical) {
        int dx = m_anchorSide == FloatingToolBar::Left ? 2 : 4;
        bufferPainter.drawLine(dx, 6, dx + myWidth - 8, 6);
        bufferPainter.drawLine(dx, 9, dx + myWidth - 8, 9);
        bufferPainter.setPen(pal.color(QPalette::Active, QPalette::Light));
        bufferPainter.drawLine(dx + 1, 7, dx + myWidth - 7, 7);
        bufferPainter.drawLine(dx + 1, 10, dx + myWidth - 7, 10);
    } else {
        int dy = m_anchorSide == FloatingToolBar::Top ? 2 : 4;
        bufferPainter.drawLine(6, dy, 6, dy + myHeight - 8);
        bufferPainter.drawLine(9, dy, 9, dy + myHeight - 8);
        bufferPainter.setPen(pal.color(QPalette::Active, QPalette::Light));
        bufferPainter.drawLine(7, dy + 1, 7, dy + myHeight - 7);
        bufferPainter.drawLine(10, dy + 1, 10, dy + myHeight - 7);
    }

    setUpdatesEnabled(prevUpdates);
}

void FloatingToolBar::reposition()
{
    // note: hiding widget here will gives better gfx, but ends drag operation
    // rebuild widget and move it to its final place
    buildToolBar();
    if (!m_visible) {
        m_currentPosition = getOuterPoint();
        m_endPosition = getInnerPoint();
    } else {
        m_currentPosition = getInnerPoint();
        m_endPosition = getInnerPoint();
    }
    move(m_currentPosition);
}

QPoint FloatingToolBar::getInnerPoint() const
{
    // returns the final position of the widget
    if (m_anchorSide == FloatingToolBar::Left) {
        return QPoint(0, (m_anchorWidget->height() - height()) / 2);
    }
    if (m_anchorSide == FloatingToolBar::Top) {
        return QPoint((m_anchorWidget->width() - width()) / 2, 0);
    }
    if (m_anchorSide == FloatingToolBar::Right) {
        return QPoint(m_anchorWidget->width() - width() + toolBarRBMargin, (m_anchorWidget->height() - height()) / 2);
    }
    return QPoint((m_anchorWidget->width() - width()) / 2, m_anchorWidget->height() - height() + toolBarRBMargin);
}

QPoint FloatingToolBar::getOuterPoint() const
{
    // returns the point from which the transition starts
    if (m_anchorSide == FloatingToolBar::Left) {
        return QPoint(-width(), (m_anchorWidget->height() - height()) / 2);
    }
    if (m_anchorSide == FloatingToolBar::Top) {
        return QPoint((m_anchorWidget->width() - width()) / 2, -height());
    }
    if (m_anchorSide == FloatingToolBar::Right) {
        return QPoint(m_anchorWidget->width() + toolBarRBMargin, (m_anchorWidget->height() - height()) / 2);
    }
    return QPoint((m_anchorWidget->width() - width()) / 2, m_anchorWidget->height() + toolBarRBMargin);
}

int FloatingToolBar::distanceFromEdge(const QPoint &pos) const
{
    const QRect area = m_anchorWidget->rect();
    QRect edge = QRect(getInnerPoint(), size()) & area;
    switch (m_anchorSide) {
    case FloatingToolBar::Left:
        edge.setRight(area.left());
        break;
    case FloatingToolBar::Top:
        edge.setBottom(area.top());
        break;
    case FloatingToolBar::Right:
        edge.setLeft(area.right());
        break;
    case FloatingToolBar::Bottom:
        edge.setTop(area.bottom());
        break;
    }
    const QPoint nearest(qBound(edge.left(), pos.x(), edge.right()), qBound(edge.top(), pos.y(), edge.bottom()));
    return qRound(QLineF(pos, nearest).length());
}

void FloatingToolBar::updateGlow(int distance)
{
    m_glow->glow(m_anchorSide, QRect(getInnerPoint(), size()), qMax(0.0, 1.0 - qreal(distance) / glowDistance));
}

void FloatingToolBar::animate()
{
    if (style()->styleHint(QStyle::SH_Widget_Animate, nullptr, this)) {
        // move currentPosition towards endPosition
        int dX = m_endPosition.x() - m_currentPosition.x();
        int dY = m_endPosition.y() - m_currentPosition.y();
        dX = dX / 6 + qMax(-1, qMin(1, dX));
        dY = dY / 6 + qMax(-1, qMin(1, dY));
        m_currentPosition.setX(m_currentPosition.x() + dX);
        m_currentPosition.setY(m_currentPosition.y() + dY);
    } else {
        m_currentPosition = m_endPosition;
    }

    move(m_currentPosition);

    // handle arrival to the end
    if (m_currentPosition == m_endPosition) {
        m_animTimer->stop();
        switch (m_animState) {
        case Hiding:
            m_visible = false;
            m_animState = Still;
            if (m_toDelete) {
                deleteLater();
            }
            break;
        case Showing:
            m_visible = true;
            m_animState = Still;
            break;
        default:
            qCDebug(KRDC) << "Illegal state";
        }
    }
}

#include "floatingtoolbar.moc"
