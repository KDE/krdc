/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef FAKESPICESERVER_H
#define FAKESPICESERVER_H

#include <QList>
#include <QPoint>
#include <QTcpServer>

#include <spice.h>

/** A SPICE server without a display, guest agent or tablet, so the client has to send relative mouse movement. */
class FakeSpiceServer : public QTcpServer
{
    Q_OBJECT

public:
    FakeSpiceServer();
    ~FakeSpiceServer() override;

    /** The bytes of the PC (XT) scan codes in the order received. */
    QList<quint8> scanCodes;
    /** All mouse movement so far, as the client may merge several movements into one. */
    QPoint mouseMovement;

protected:
    void incomingConnection(qintptr socket) override;

private:
    struct Keyboard : SpiceKbdInstance {
        FakeSpiceServer *server;
    };
    struct Mouse : SpiceMouseInstance {
        FakeSpiceServer *server;
    };

    static void onScanCode(SpiceKbdInstance *keyboard, uint8_t code);
    static void onMouseMotion(SpiceMouseInstance *mouse, int dx, int dy, int dz, uint32_t buttons);

    SpiceServer *m_server = nullptr;
    Keyboard m_keyboard{};
    Mouse m_mouse{};
};

#endif
