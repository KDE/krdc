/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef FAKECONNECTION_H
#define FAKECONNECTION_H

#include "hostsettings.h"
#include "remoteconnection.h"

#include <KConfig>
#include <KConfigGroup>

#include <QKeyEvent>

/** A connection without a server, which ignores all input. Tests override what they record. */
class FakeConnection : public RemoteConnection
{
public:
    explicit FakeConnection(RemoteStatus initialStatus = Connected)
    {
        setStatus(initialStatus);
    }

    HostSettings *hostSettings() override
    {
        return &m_settings;
    }
    void sendWheelEvent(QWheelEvent *) override
    {
    }
    void sendMouseEvent(QMouseEvent *) override
    {
    }

protected:
    bool startConnection() override
    {
        return true;
    }
    void startQuittingConnection() override
    {
    }
    void handleKeyEvent(QKeyEvent *) override
    {
    }
    void handleLocalClipboardChanged(const QMimeData *) override
    {
    }

private:
    KConfig m_config{QString(), KConfig::SimpleConfig}; // in memory
    HostSettings m_settings{m_config.group(QStringLiteral("host"))};
};

inline QString keyEventString(bool press, int key, quint32 scanCode, quint32 keysym)
{
    return QString::asprintf("%s key %#x scan %u keysym %#x", press ? "press" : "release", key, scanCode, keysym);
}

/** Records the key events it would send to the server, as keyEventString() formats them. */
class RecordingConnection : public FakeConnection
{
public:
    QStringList events;

protected:
    void handleKeyEvent(QKeyEvent *event) override
    {
        events << keyEventString(event->type() == QEvent::KeyPress, event->key(), event->nativeScanCode(), event->nativeVirtualKey());
    }
};

#endif
