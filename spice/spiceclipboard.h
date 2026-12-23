/*
    SPDX-FileCopyrightText: 2024 KRDC Contributors

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef SPICECLIPBOARD_H
#define SPICECLIPBOARD_H

#include <QByteArray>
#include <QList>
#include <QObject>

#include <spice-client-glib-2.0/spice-client.h>

class QMimeData;
class RemoteConnection;

/**
 * Exchanges the clipboard with the guest agent. Runs on the GUI thread, including the GLib callbacks.
 */
class SpiceClipboard : public QObject
{
    Q_OBJECT

public:
    explicit SpiceClipboard(RemoteConnection *connection);
    ~SpiceClipboard() override;

    // Takes no reference: pass nullptr before the channel goes away.
    void setChannel(SpiceMainChannel *channel);
    // Announces new local clipboard content to the guest, which then requests it.
    void offer(const QMimeData *data);

private:
    bool exchangeAllowed() const;

    // GLib callbacks for the main channel's clipboard signals
    static gboolean cbGrab(SpiceMainChannel *channel, guint selection, guint32 *types, guint ntypes, gpointer data);
    static gboolean cbRequest(SpiceMainChannel *channel, guint selection, guint32 type, gpointer data);
    static void cbData(SpiceMainChannel *channel, guint selection, guint32 type, guchar *content, guint size, gpointer data);

    // Handlers queued by the callbacks above
    void onGrab(const QList<guint32> &types);
    void onData(guint32 type, const QByteArray &content);

    RemoteConnection *const m_connection;
    SpiceMainChannel *m_channel = nullptr;
};

#endif // SPICECLIPBOARD_H
