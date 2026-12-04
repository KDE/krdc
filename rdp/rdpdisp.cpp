/*
 * SPDX-FileCopyrightText: 2025 Fabio Bas <ctrlaltca@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "rdpdisp.h"
#include "krdc_debug.h"
#include "rdpsession.h"
#include "rdpview.h"

#include <freerdp/version.h>

UINT RdpDisplay::onDisplayControlCaps(DispClientContext *disp, UINT32 maxNumMonitors, UINT32 maxMonitorAreaFactorA, UINT32 maxMonitorAreaFactorB)
{
    qCDebug(KRDC) << "DisplayControlCaps: MaxNumMonitors=" << maxNumMonitors << "MaxMonitorAreaFactorA=" << maxMonitorAreaFactorA
                  << "MaxMonitorAreaFactorB=" << maxMonitorAreaFactorB;

    // The server drops layouts sent before its caps.
    if (auto display = reinterpret_cast<RdpDisplay *>(disp->custom)) {
        display->onCapsReceived();
    }

    return CHANNEL_RC_OK;
}

void RdpDisplay::onCapsReceived()
{
    {
        std::lock_guard lock(m_mutex);
        m_capsReceived = true;
        // Anything sent earlier was dropped.
        m_lastSentSize = desktopSize();
        if (!m_requestedSize.isValid() || m_requestedSize == m_lastSentSize) {
            return;
        }
    }

    m_updateTimer.start(std::bind(&RdpDisplay::onUpdateTimer, this));
}

QSize RdpDisplay::desktopSize() const
{
    auto settings = reinterpret_cast<rdpContext *>(m_krdp)->settings;
    WINPR_ASSERT(settings);

    return QSize(freerdp_settings_get_uint32(settings, FreeRDP_DesktopWidth), freerdp_settings_get_uint32(settings, FreeRDP_DesktopHeight));
}

bool RdpDisplay::sendResizeEvent(const QSize newSize)
{
    if (!newSize.isValid()) {
        return false;
    }

    {
        std::lock_guard lock(m_mutex);
        if (newSize == m_requestedSize) {
            return false;
        }
        m_requestedSize = newSize;
        if (!m_capsReceived) {
            qCDebug(KRDC) << "RDP resize deferred until display control is ready:" << newSize;
            return true;
        }
    }

    m_updateTimer.start(std::bind(&RdpDisplay::onUpdateTimer, this));

    return true;
}

void RdpDisplay::onUpdateTimer()
{
    auto ctx = reinterpret_cast<rdpContext *>(m_krdp);
    WINPR_ASSERT(ctx);

    auto settings = ctx->settings;
    WINPR_ASSERT(settings);

    QSize size;
    {
        std::lock_guard lock(m_mutex);
        if (!m_capsReceived || !m_requestedSize.isValid() || m_requestedSize == m_lastSentSize) {
            return;
        }
        size = m_requestedSize;
        m_lastSentSize = size;
    }

    qCDebug(KRDC) << "RDP resize event:" << size;

    // TODO Multi monitor, orientation and dpi support

    DISPLAY_CONTROL_MONITOR_LAYOUT layout;
    layout.Flags = DISPLAY_CONTROL_MONITOR_PRIMARY;
    layout.Top = 0;
    layout.Left = 0;
    layout.Width = size.width();
    layout.Height = size.height();
    layout.Orientation = freerdp_settings_get_uint16(settings, FreeRDP_DesktopOrientation);
    layout.DesktopScaleFactor = freerdp_settings_get_uint32(settings, FreeRDP_DesktopScaleFactor);
    layout.DeviceScaleFactor = freerdp_settings_get_uint32(settings, FreeRDP_DeviceScaleFactor);
    layout.PhysicalWidth = size.width();
    layout.PhysicalHeight = size.height();

    const UINT rc = m_dispctx->SendMonitorLayout(m_dispctx, 1, &layout);
    if (rc != CHANNEL_RC_OK) {
        qCWarning(KRDC) << "Failed sending RDP monitor layout:" << rc;
    }
}

RdpDisplay::RdpDisplay(RdpContext *krdp, DispClientContext *dispctx, const QSize requestedSize)
{
    m_krdp = krdp;

    auto ctx = reinterpret_cast<rdpContext *>(m_krdp);
    WINPR_ASSERT(ctx);

    m_requestedSize = requestedSize;
    m_lastSentSize = desktopSize();

    m_dispctx = dispctx;
    dispctx->custom = reinterpret_cast<void *>(this);
    dispctx->DisplayControlCaps = onDisplayControlCaps;
}

RdpDisplay::~RdpDisplay()
{
    m_updateTimer.stop();
    m_dispctx->custom = nullptr;
    m_dispctx = nullptr;
}
