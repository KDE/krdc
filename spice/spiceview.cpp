/*
    SPDX-FileCopyrightText: 2024 KRDC Contributors

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "spiceview.h"
#include "spiceconnection.h"

#include <utility>

SpiceView::SpiceView(SpiceConnection *connection, QWidget *parent)
    : RemoteView(connection, parent)
    , m_spiceConnection(connection)
{
    setAttribute(Qt::WA_OpaquePaintEvent);
    setFocusPolicy(Qt::WheelFocus);
}

// Without scroll bars, which must not shrink the guest's desktop
QSize SpiceView::availableSize() const
{
    return sizeWithoutScrollBars();
}

void SpiceView::enableScaling(bool scale)
{
    m_scale = scale;
    setMinimumSize(0, 0);
    setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
    const QSize frameSize = m_spiceConnection->framebufferSize();
    if (m_scale) {
        if (!frameSize.isEmpty() && parentWidget()) {
            const QSize size = availableSize();
            scaleResize(size.width(), size.height());
        }
    } else {
        if (!frameSize.isEmpty()) {
            applyZoomFactors();
            resize(qRound(frameSize.width() * m_horizontalFactor), qRound(frameSize.height() * m_verticalFactor));
        } else {
            m_horizontalFactor = 1.0;
            m_verticalFactor = 1.0;
        }
    }
    update();
}

void SpiceView::applyZoomFactors()
{
    m_horizontalFactor = m_verticalFactor = zoomFactor() / devicePixelRatioF();
}

void SpiceView::showLocalCursor(LocalCursorState state)
{
    RemoteView::showLocalCursor(state);
    // Without the local cursor, the next cursor of the remote desktop applies
    setCursor(localDefaultCursor());
}

void SpiceView::scaleResize(int w, int h)
{
    const QSize frameSize = m_spiceConnection->framebufferSize();
    if (frameSize.isEmpty()) {
        return;
    }

    if (m_scale) {
        // Scaling: stretch widget to fill viewport.
        m_horizontalFactor = static_cast<qreal>(w) / frameSize.width();
        m_verticalFactor = static_cast<qreal>(h) / frameSize.height();
        resize(w, h);
    } else {
        applyZoomFactors();
    }
    update();

    // Zoom only changes the displayed size, the resolution follows the viewport.
    m_spiceConnection->requestSize((QSizeF(w, h) * devicePixelRatioF()).toSize());
}

void SpiceView::handleDevicePixelRatioChange()
{
    if (m_scale && parentWidget()) {
        scaleResize(parentWidget()->width(), parentWidget()->height());
    }
    // Re-request at the new physical resolution.
    m_spiceConnection->requestSize(size() * devicePixelRatioF());
}

void SpiceView::updateConfiguration()
{
    RemoteView::updateConfiguration();

    if (m_spiceConnection->isQuitting() || m_spiceConnection->framebufferSize().isEmpty()) {
        return;
    }

    const bool scale = m_spiceConnection->hostSettings()->windowedScale();
    if (!window()->isFullScreen() && scale != m_scale) {
        enableScaling(scale);
    }

    if (!m_spiceConnection->hasFixedSize() && parentWidget()) {
        const QSize size = availableSize();
        scaleResize(size.width(), size.height());
    }
}

void SpiceView::handleFramebufferResized()
{
    const QSize frameSize = m_spiceConnection->framebufferSize();
    // Unzoomed: the guest agent sizes the desktop to the window, which a zoomed window would grow
    const QSize logicalSize = (QSizeF(frameSize) / devicePixelRatioF()).toSize();

    if (m_firstFrame) {
        setMinimumSize(0, 0);
        setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
    }
    // Only a fixed resolution resizes the window later: when the guest follows the window, both chasing each other would oscillate.
    if (std::exchange(m_firstFrame, false) || m_spiceConnection->hasFixedSize()) {
        Q_EMIT framebufferSizeChanged(logicalSize.width(), logicalSize.height());
    }

    if (m_scale) {
        // Scaling: widget fills the viewport; factors map viewport→frame.
        const int vpW = width() > 0 ? width() : logicalSize.width();
        const int vpH = height() > 0 ? height() : logicalSize.height();
        m_horizontalFactor = static_cast<qreal>(vpW) / frameSize.width();
        m_verticalFactor = static_cast<qreal>(vpH) / frameSize.height();
        resize(vpW, vpH);
    } else {
        applyZoomFactors();
        resize(qRound(frameSize.width() * m_horizontalFactor), qRound(frameSize.height() * m_verticalFactor));
    }

    update();
}
