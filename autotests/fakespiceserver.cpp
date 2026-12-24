/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "fakespiceserver.h"

#include <QSocketNotifier>
#include <QTimer>

// spice-server only declares these two, for the event loop it runs in to define

struct SpiceTimer : QTimer {
    Q_OBJECT
};

struct SpiceWatch : QObject {
    Q_OBJECT

public:
    SpiceWatch(int fd, int events, SpiceWatchFunc callback, void *opaque)
        : read(fd, QSocketNotifier::Read)
        , write(fd, QSocketNotifier::Write)
    {
        setEvents(events);
        connect(&read, &QSocketNotifier::activated, this, [=] {
            callback(fd, SPICE_WATCH_EVENT_READ, opaque);
        });
        connect(&write, &QSocketNotifier::activated, this, [=] {
            callback(fd, SPICE_WATCH_EVENT_WRITE, opaque);
        });
    }

    void setEvents(int events)
    {
        read.setEnabled(events & SPICE_WATCH_EVENT_READ);
        write.setEnabled(events & SPICE_WATCH_EVENT_WRITE);
    }

    QSocketNotifier read;
    QSocketNotifier write;
};

static SpiceTimer *addTimer(SpiceTimerFunc callback, void *opaque)
{
    auto *timer = new SpiceTimer;
    timer->setSingleShot(true);
    QObject::connect(timer, &QTimer::timeout, timer, [=] {
        callback(opaque);
    });
    return timer;
}

static void restartTimer(SpiceTimer *timer, uint32_t ms)
{
    timer->start(int(ms));
}

static void cancelTimer(SpiceTimer *timer)
{
    timer->stop();
}

// Timers and watches can be removed from their own callback
static void removeTimer(SpiceTimer *timer)
{
    timer->stop();
    timer->deleteLater();
}

static SpiceWatch *addWatch(int fd, int events, SpiceWatchFunc callback, void *opaque)
{
    return new SpiceWatch(fd, events, callback, opaque);
}

static void updateWatch(SpiceWatch *watch, int events)
{
    watch->setEvents(events);
}

static void removeWatch(SpiceWatch *watch)
{
    watch->setEvents(0);
    watch->deleteLater();
}

static uint8_t keyboardLeds(SpiceKbdInstance *)
{
    return 0;
}

static void ignoreButtons(SpiceMouseInstance *, uint32_t)
{
}

static void ignoreChannelEvent(int, SpiceChannelEventInfo *)
{
}

FakeSpiceServer::FakeSpiceServer()
    : m_server(spice_server_new())
{
    static SpiceCoreInterface core = {
        .base = {SPICE_INTERFACE_CORE, "Qt event loop", SPICE_INTERFACE_CORE_MAJOR, SPICE_INTERFACE_CORE_MINOR},
        .timer_add = addTimer,
        .timer_start = restartTimer,
        .timer_cancel = cancelTimer,
        .timer_remove = removeTimer,
        .watch_add = addWatch,
        .watch_update_mask = updateWatch,
        .watch_remove = removeWatch,
        .channel_event = ignoreChannelEvent,
    };
    static const SpiceKbdInterface keyboard = {
        .base = {SPICE_INTERFACE_KEYBOARD, "keyboard", SPICE_INTERFACE_KEYBOARD_MAJOR, SPICE_INTERFACE_KEYBOARD_MINOR},
        .push_scan_freg = onScanCode,
        .get_leds = keyboardLeds,
    };
    static const SpiceMouseInterface mouse = {
        .base = {SPICE_INTERFACE_MOUSE, "mouse", SPICE_INTERFACE_MOUSE_MAJOR, SPICE_INTERFACE_MOUSE_MINOR},
        .motion = onMouseMotion,
        .buttons = ignoreButtons,
    };

    spice_server_set_noauth(m_server);
    if (spice_server_init(m_server, &core) != 0) {
        qFatal("Cannot start the SPICE server");
    }

    m_keyboard.base.sif = &keyboard.base;
    m_keyboard.server = this;
    m_mouse.base.sif = &mouse.base;
    m_mouse.server = this;
    if (spice_server_add_interface(m_server, &m_keyboard.base) != 0 || spice_server_add_interface(m_server, &m_mouse.base) != 0) {
        qFatal("Cannot add the SPICE input devices");
    }
    spice_server_vm_start(m_server);

    if (!listen(QHostAddress::LocalHost)) {
        qFatal("Cannot listen: %s", qPrintable(errorString()));
    }
}

FakeSpiceServer::~FakeSpiceServer()
{
    close();
    spice_server_destroy(m_server);
}

// Called for each channel of the client
void FakeSpiceServer::incomingConnection(qintptr socket)
{
    spice_server_add_client(m_server, int(socket), false);
}

void FakeSpiceServer::onScanCode(SpiceKbdInstance *keyboard, uint8_t code)
{
    static_cast<Keyboard *>(keyboard)->server->scanCodes << code;
}

void FakeSpiceServer::onMouseMotion(SpiceMouseInstance *mouse, int dx, int dy, int, uint32_t)
{
    static_cast<Mouse *>(mouse)->server->mouseMovement += QPoint(dx, dy);
}

#include "fakespiceserver.moc"
