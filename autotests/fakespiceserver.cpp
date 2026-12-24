/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "fakespiceserver.h"

#include <QDataStream>
#include <QSocketNotifier>
#include <QTimer>
#include <QtEndian>

#include <algorithm>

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

// Owns the watches: spice-server never removes those of clients that are still connecting when it is destroyed
static QObject *currentServer = nullptr;

static SpiceWatch *addWatch(int fd, int events, SpiceWatchFunc callback, void *opaque)
{
    auto *watch = new SpiceWatch(fd, events, callback, opaque);
    watch->setParent(currentServer);
    return watch;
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

static void ignoreAgentState(SpiceCharDeviceInstance *, int)
{
}

// Little endian, as all SPICE messages
template<typename... Values>
static QByteArray packed(Values... values)
{
    QByteArray bytes;
    QDataStream stream(&bytes, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);
    (stream << ... << values);
    return bytes;
}

static QList<quint32> unpacked(const QByteArray &bytes)
{
    QList<quint32> values(bytes.size() / qsizetype(sizeof(quint32)));
    qFromLittleEndian<quint32>(bytes.constData(), values.size(), values.data());
    return values;
}

// The selection and its padding, which start all clipboard messages
static constexpr int SelectionSize = 4;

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
        .buttons = onMouseButtons,
    };

    currentServer = this;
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
    static_cast<Keyboard *>(keyboard)->server->scanCodes.append(char(code));
}

void FakeSpiceServer::onMouseMotion(SpiceMouseInstance *mouse, int dx, int dy, int dz, uint32_t buttons)
{
    FakeSpiceServer *server = static_cast<Mouse *>(mouse)->server;
    server->mouseMovement += QPoint(dx, dy);
    server->wheelMovement += dz;
    onMouseButtons(mouse, buttons);
}

void FakeSpiceServer::onMouseButtons(SpiceMouseInstance *mouse, uint32_t buttons)
{
    QList<uint> &states = static_cast<Mouse *>(mouse)->server->buttonStates;
    if (buttons != (states.isEmpty() ? 0 : states.last())) {
        states << buttons;
    }
}

void FakeSpiceServer::requirePassword(const QByteArray &password)
{
    spice_server_set_ticket(m_server, password.constData(), 0, false, false);
}

void FakeSpiceServer::startAgent()
{
    static const SpiceCharDeviceInterface agent = {
        .base = {SPICE_INTERFACE_CHAR_DEVICE, "agent", SPICE_INTERFACE_CHAR_DEVICE_MAJOR, SPICE_INTERFACE_CHAR_DEVICE_MINOR},
        .state = ignoreAgentState,
        .write = writeToAgent,
        .read = readFromAgent,
        .event = nullptr,
        .flags = SPICE_CHAR_DEVICE_NOTIFY_WRITABLE,
    };
    m_agent.base.sif = &agent.base;
    m_agent.subtype = "vdagent";
    m_agent.server = this;
    if (spice_server_add_interface(m_server, &m_agent.base) != 0) {
        qFatal("Cannot add the SPICE agent");
    }
}

void FakeSpiceServer::pingClient()
{
    announceCapabilities(true);
}

void FakeSpiceServer::announceCapabilities(bool requestReply)
{
    static constexpr quint32 capabilities = 1 << VD_AGENT_CAP_MONITORS_CONFIG | 1 << VD_AGENT_CAP_CLIPBOARD_BY_DEMAND | 1 << VD_AGENT_CAP_CLIPBOARD_SELECTION;
    sendAgentMessage(VD_AGENT_ANNOUNCE_CAPABILITIES, packed(quint32(requestReply), capabilities));
}

void FakeSpiceServer::offerClipboard(const QList<quint32> &types, quint8 selection)
{
    QByteArray data = packed(quint32(selection));
    for (const quint32 type : types) {
        data += packed(type);
    }
    sendAgentMessage(VD_AGENT_CLIPBOARD_GRAB, data);
}

void FakeSpiceServer::requestClipboard(quint32 type)
{
    sendAgentMessage(VD_AGENT_CLIPBOARD_REQUEST, packed(quint32(VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD), type));
}

void FakeSpiceServer::sendClipboard(quint32 type, const QByteArray &content)
{
    sendAgentMessage(VD_AGENT_CLIPBOARD, packed(quint32(VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD), type) + content);
}

void FakeSpiceServer::sendAgentMessage(quint32 type, const QByteArray &data)
{
    const QByteArray message = packed(quint32(VD_AGENT_PROTOCOL), type, quint64(0), quint32(data.size())) + data;
    m_fromAgent += packed(quint32(VDP_CLIENT_PORT), quint32(message.size())) + message;
    spice_server_char_device_wakeup(&m_agent);
}

int FakeSpiceServer::readFromAgent(SpiceCharDeviceInstance *agent, uint8_t *buffer, int size)
{
    QByteArray &output = static_cast<Agent *>(agent)->server->m_fromAgent;
    const int count = std::min(size, int(output.size()));
    std::copy_n(output.constData(), count, buffer);
    output.remove(0, count);
    return count;
}

int FakeSpiceServer::writeToAgent(SpiceCharDeviceInstance *agent, const uint8_t *data, int size)
{
    FakeSpiceServer *server = static_cast<Agent *>(agent)->server;
    server->m_toAgent.append(reinterpret_cast<const char *>(data), size);

    // Messages come in chunks, each with a port and a size
    QByteArray &input = server->m_toAgent;
    while (input.size() >= qsizetype(sizeof(VDIChunkHeader))) {
        const QList<quint32> chunk = unpacked(input.first(sizeof(VDIChunkHeader)));
        const qsizetype end = qsizetype(sizeof(VDIChunkHeader)) + chunk.at(1);
        if (input.size() < end) {
            break;
        }
        if (chunk.at(0) == VDP_CLIENT_PORT) {
            server->m_agentMessage += input.sliced(sizeof(VDIChunkHeader), chunk.at(1));
        }
        input.remove(0, end);

        QByteArray &message = server->m_agentMessage;
        if (message.size() >= qsizetype(sizeof(VDAgentMessage))) {
            const QList<quint32> header = unpacked(message.first(sizeof(VDAgentMessage)));
            if (message.size() == qsizetype(sizeof(VDAgentMessage)) + header.at(4)) {
                server->handleAgentMessage(header.at(1), message.sliced(sizeof(VDAgentMessage)));
                message.clear();
            }
        }
    }
    return size;
}

void FakeSpiceServer::handleAgentMessage(quint32 type, const QByteArray &data)
{
    switch (type) {
    case VD_AGENT_ANNOUNCE_CAPABILITIES: {
        ++agentReplies;
        const bool requestsReply = unpacked(data).at(0) != 0;
        if (requestsReply) {
            announceCapabilities(false);
        }
        break;
    }
    case VD_AGENT_MONITORS_CONFIG: {
        // Count, flags, then the height and width of the first monitor
        const QList<quint32> values = unpacked(data);
        requestedSizes << QSize(int(values.at(3)), int(values.at(2)));
        break;
    }
    case VD_AGENT_CLIPBOARD_GRAB:
        clipboardOffers << unpacked(data.sliced(SelectionSize));
        break;
    case VD_AGENT_CLIPBOARD_REQUEST:
        clipboardRequests << unpacked(data).at(1);
        break;
    case VD_AGENT_CLIPBOARD:
        clipboardContents << data.sliced(SelectionSize + sizeof(quint32));
        break;
    default:
        break;
    }
}

#include "fakespiceserver.moc"
