/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "zoomslideraction.h"

#include <KLocalizedString>

#include <QAccessibleWidget>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMenu>
#include <QSlider>
#include <QStyle>
#include <QToolButton>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>

namespace
{
// Logarithmic, so that 100% is in the middle
constexpr int stepsPerDoubling = 100;
// In slider steps, about 2%
constexpr int levelSnapDistance = 3;

int sliderValue(qreal zoom)
{
    return qRound(std::log2(zoom) * stepsPerDoubling);
}

qreal zoomAt(int value)
{
    return std::exp2(qreal(value) / stepsPerDoubling);
}

QString percentText(qreal zoom)
{
    return i18nc("@action:button zoom level, %1 is a percentage", "%1%", qRound(zoom * 100));
}

// Steps like Zoom In and Zoom Out, as single steps of the slider would snap back to the same level
class ZoomSlider : public QSlider
{
    Q_OBJECT

public:
    ZoomSlider(QAction *zoomOutAction, QAction *zoomInAction, QWidget *parent)
        : QSlider(Qt::Horizontal, parent)
        , m_zoomOutAction(zoomOutAction)
        , m_zoomInAction(zoomInAction)
    {
    }

    std::function<void()> focusedByMouse;

protected:
    void focusInEvent(QFocusEvent *event) override
    {
        QSlider::focusInEvent(event);
        if (event->reason() == Qt::MouseFocusReason && focusedByMouse) {
            focusedByMouse();
        }
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->modifiers() == Qt::NoModifier && (event->key() == Qt::Key_Left || event->key() == Qt::Key_Right)) {
            step((event->key() == Qt::Key_Right) != isRightToLeft());
        } else {
            // Up, Down and the rest move in the menu
            event->ignore();
        }
    }

    void wheelEvent(QWheelEvent *event) override
    {
        m_wheelDelta += event->angleDelta().y() - event->angleDelta().x();
        while (std::abs(m_wheelDelta) >= QWheelEvent::DefaultDeltasPerStep) {
            const bool zoomIn = m_wheelDelta > 0;
            step(zoomIn);
            m_wheelDelta += zoomIn ? -QWheelEvent::DefaultDeltasPerStep : QWheelEvent::DefaultDeltasPerStep;
        }
    }

private:
    void step(bool zoomIn)
    {
        (zoomIn ? m_zoomInAction : m_zoomOutAction)->trigger();
    }

    QAction *m_zoomOutAction;
    QAction *m_zoomInAction;
    int m_wheelDelta = 0;
};

// Gives screen readers the zoom instead of the slider position
class ZoomSliderAccessible : public QAccessibleWidget, public QAccessibleValueInterface
{
public:
    explicit ZoomSliderAccessible(QSlider *slider)
        : QAccessibleWidget(slider, QAccessible::Slider)
    {
    }

    void *interface_cast(QAccessible::InterfaceType type) override
    {
        if (type == QAccessible::ValueInterface) {
            return static_cast<QAccessibleValueInterface *>(this);
        }
        return QAccessibleWidget::interface_cast(type);
    }

    QString text(QAccessible::Text type) const override
    {
        return type == QAccessible::Value ? percentText(zoomAt(slider()->value())) : QAccessibleWidget::text(type);
    }

    QVariant currentValue() const override
    {
        return percent(slider()->value());
    }

    void setCurrentValue(const QVariant &value) override
    {
        slider()->setValue(sliderValue(value.toReal() / 100));
    }

    QVariant maximumValue() const override
    {
        return percent(slider()->maximum());
    }

    QVariant minimumValue() const override
    {
        return percent(slider()->minimum());
    }

    QVariant minimumStepSize() const override
    {
        return 1;
    }

private:
    QSlider *slider() const
    {
        return static_cast<QSlider *>(widget());
    }

    static int percent(int value)
    {
        return qRound(zoomAt(value) * 100);
    }
};

QAccessibleInterface *zoomSliderAccessibleFactory(const QString &className, QObject *object)
{
    if (className == QLatin1String("QSlider") && qobject_cast<ZoomSlider *>(object)) {
        return new ZoomSliderAccessible(static_cast<QSlider *>(object));
    }
    return nullptr;
}
}

ZoomSliderAction::ZoomSliderAction(QAction *zoomOutAction, QAction *zoomInAction, const QList<qreal> &levels, QObject *parent)
    : QWidgetAction(parent)
    , m_zoomOutAction(zoomOutAction)
    , m_zoomInAction(zoomInAction)
    , m_levels(levels)
{
    setText(i18nc("@label:slider", "Zoom"));
    QAccessible::installFactory(zoomSliderAccessibleFactory);
}

void ZoomSliderAction::setZoom(qreal zoom)
{
    m_zoom = zoom;
    const auto widgets = createdWidgets();
    for (QWidget *widget : widgets) {
        // Also while dragging, so the handle snaps to the level
        auto *slider = widget->findChild<QSlider *>();
        const QSignalBlocker blocker(slider);
        slider->setValue(sliderValue(zoom));
    }
}

QWidget *ZoomSliderAction::createWidget(QWidget *parent)
{
    auto *menu = qobject_cast<QMenu *>(parent);
    if (!menu) {
        return nullptr;
    }

    auto *widget = new QWidget(parent);
    auto *layout = new QHBoxLayout(widget);
    const int margin = widget->style()->pixelMetric(QStyle::PM_LayoutHorizontalSpacing);
    layout->setContentsMargins(margin, 0, 2 * margin, 0);

    const auto addButton = [widget, layout](QAction *action) {
        auto *button = new QToolButton(widget);
        button->setDefaultAction(action);
        button->setAutoRaise(true);
        // The slider takes Left and Right instead
        button->setFocusPolicy(Qt::NoFocus);
        layout->addWidget(button);
    };

    addButton(m_zoomOutAction);

    auto *slider = new ZoomSlider(m_zoomOutAction, m_zoomInAction, widget);
    slider->setRange(sliderValue(m_levels.constFirst()), sliderValue(m_levels.constLast()));
    slider->setPageStep(stepsPerDoubling / 2);
    slider->setValue(sliderValue(m_zoom));
    slider->setMinimumWidth(slider->fontMetrics().averageCharWidth() * 20);
    slider->setAccessibleName(text());
    slider->setToolTip(i18nc("@info:tooltip %1 and %2 are zoom levels, such as 25% and 400%",
                             "Drag to zoom between %1 and %2",
                             percentText(m_levels.constFirst()),
                             percentText(m_levels.constLast())));
    layout->addWidget(slider, 1);

    addButton(m_zoomInAction);

    // The menu does not give focus to widgets, so Left and Right would not reach the slider
    connect(menu, &QMenu::hovered, slider, [this, menu, slider](QAction *action) {
        if (action == this) {
            slider->setFocus(Qt::TabFocusReason);
        } else if (slider->hasFocus()) {
            menu->setFocus(Qt::PopupFocusReason);
        }
    });
    // and Up and Down continue from the slider after clicking it
    slider->focusedByMouse = [this, menu]() {
        menu->setActiveAction(this);
    };

    connect(slider, &QSlider::valueChanged, this, [this, slider](int value) {
        // The nearest zoom level, otherwise a round percentage
        const auto level = std::find_if(m_levels.cbegin(), m_levels.cend(), [value](qreal level) {
            return std::abs(value - sliderValue(level)) <= levelSnapDistance;
        });
        qreal zoom;
        if (level != m_levels.cend()) {
            zoom = *level;
        } else {
            const int percentStep = zoomAt(value) < 2 ? 5 : 10;
            zoom = std::clamp(qRound(zoomAt(value) * 100 / percentStep) * percentStep / 100.0, m_levels.constFirst(), m_levels.constLast());
        }
        m_dragged = slider->isSliderDown();
        Q_EMIT zoomRequested(zoom, !m_dragged);
    });
    connect(slider, &QSlider::sliderReleased, this, [this]() {
        // Not after a click on the handle, which would leave Fit to Window
        if (m_dragged) {
            m_dragged = false;
            Q_EMIT zoomRequested(m_zoom, true);
        }
    });

    return widget;
}

#include "zoomslideraction.moc"
