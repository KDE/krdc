/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef FAKESPICESERVER_H
#define FAKESPICESERVER_H

#include <QByteArray>
#include <QList>
#include <QPoint>
#include <QSize>
#include <QTcpServer>

#include <spice.h>

/** A SPICE server without a display or tablet, so the client has to send relative mouse movement. */
class FakeSpiceServer : public QTcpServer
{
    Q_OBJECT

public:
    FakeSpiceServer();
    ~FakeSpiceServer() override;

    void requirePassword(const QByteArray &password);
    /** Starts the guest agent. The client can use it after its first reply. */
    void startAgent();
    /** Asks the client for a reply, which it sends after it handled everything sent before. */
    void pingClient();
    /** Announces new clipboard content of the guest as VD_AGENT_CLIPBOARD_ @p types. */
    void offerClipboard(const QList<quint32> &types, quint8 selection = VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD);
    void requestClipboard(quint32 type);
    void sendClipboard(quint32 type, const QByteArray &content);

    /** The bytes of the PC (XT) scan codes in the order received. */
    QByteArray scanCodes;
    /** All mouse movement so far, as the client may merge several movements into one. */
    QPoint mouseMovement;
    /** Wheel clicks so far, up is negative. */
    int wheelMovement = 0;
    /** Each new state of the mouse buttons, as a PS/2 mask: 1 left, 2 right, 4 middle. */
    QList<uint> buttonStates;

    /** Replies to startAgent() and pingClient(). */
    int agentReplies = 0;
    QList<QSize> requestedSizes;
    QList<QList<quint32>> clipboardOffers;
    QList<quint32> clipboardRequests;
    QList<QByteArray> clipboardContents;

protected:
    void incomingConnection(qintptr socket) override;

private:
    struct Keyboard : SpiceKbdInstance {
        FakeSpiceServer *server;
    };
    struct Mouse : SpiceMouseInstance {
        FakeSpiceServer *server;
    };
    struct Agent : SpiceCharDeviceInstance {
        FakeSpiceServer *server;
    };

    static void onScanCode(SpiceKbdInstance *keyboard, uint8_t code);
    static void onMouseMotion(SpiceMouseInstance *mouse, int dx, int dy, int dz, uint32_t buttons);
    static void onMouseButtons(SpiceMouseInstance *mouse, uint32_t buttons);
    static int readFromAgent(SpiceCharDeviceInstance *agent, uint8_t *buffer, int size);
    static int writeToAgent(SpiceCharDeviceInstance *agent, const uint8_t *data, int size);

    void announceCapabilities(bool requestReply);
    void sendAgentMessage(quint32 type, const QByteArray &data);
    void handleAgentMessage(quint32 type, const QByteArray &data);

    SpiceServer *m_server = nullptr;
    Keyboard m_keyboard{};
    Mouse m_mouse{};
    Agent m_agent{};
    QByteArray m_fromAgent;
    QByteArray m_toAgent;
    QByteArray m_agentMessage;
};

#endif
