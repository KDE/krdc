/*
 * SPDX-FileCopyrightText: 2025 Fabio Bas <ctrlaltca@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <QSize>
#include <QTimer>
#include <freerdp/client/disp.h>

struct RdpContext;

/* Simple timer implementation: QTimers can only be used with threads started with QThread */
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

class RdpDisplayTimer
{
    std::mutex m_mutex;
    std::condition_variable m_stopRequested;
    std::thread m_thread;
    bool m_waiting = false;
    bool m_stopped = false;

public:
    void start(std::function<void(void)> callback)
    {
        std::lock_guard lock(m_mutex);
        if (m_waiting || m_stopped) {
            return;
        }
        if (m_thread.joinable()) {
            m_thread.join();
        }
        m_waiting = true;
        m_thread = std::thread([this, callback = std::move(callback)]() {
            {
                std::unique_lock lock(m_mutex);
                if (m_stopRequested.wait_for(lock, std::chrono::milliseconds(500), [this] {
                        return m_stopped;
                    })) {
                    return;
                }
                m_waiting = false;
            }
            callback();
        });
    }

    // Waits for a running callback, so its owner can be deleted afterwards. The timer can't be started again.
    void stop()
    {
        {
            std::lock_guard lock(m_mutex);
            m_stopped = true;
        }
        m_stopRequested.notify_all();
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }
};

/* Timer implementation end */

class RdpDisplay : public QObject
{
    Q_OBJECT

public:
    RdpDisplay(RdpContext *krdp, DispClientContext *dispctx, const QSize requestedSize);
    ~RdpDisplay();

    static UINT onDisplayControlCaps(DispClientContext *disp, UINT32 maxNumMonitors, UINT32 maxMonitorAreaFactorA, UINT32 maxMonitorAreaFactorB);

    // Held until the server sends its caps, which Windows does only after logon.
    bool sendResizeEvent(const QSize newSize);

private:
    void onCapsReceived();
    QSize desktopSize() const;

    RdpContext *m_krdp;
    DispClientContext *m_dispctx = nullptr;
    RdpDisplayTimer m_updateTimer;

    std::mutex m_mutex;
    bool m_capsReceived = false;
    QSize m_requestedSize;
    QSize m_lastSentSize;
    UINT16 m_lastSentDesktopOrientation = 0;
    UINT32 m_lastSentDesktopScaleFactor = 0;
    UINT32 m_lastSentDeviceScaleFactor = 0;

public Q_SLOTS:
    void onUpdateTimer();
};