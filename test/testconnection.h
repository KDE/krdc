/*
    SPDX-FileCopyrightText: 2008 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef TESTCONNECTION_H
#define TESTCONNECTION_H

#include "hostsettings.h"
#include "remoteconnection.h"

#include <QImage>

class TestConnection : public RemoteConnection
{
    Q_OBJECT

public:
    explicit TestConnection(const KConfigGroup &configGroup);

    QSize framebufferSize() const override;
    void withFramebuffer(const std::function<void(const QImage &)> &use) override;

    void sendMouseEvent(QMouseEvent *event) override;
    void sendWheelEvent(QWheelEvent *event) override;

    HostSettings *hostSettings() override;

protected:
    bool startConnection() override;
    void startQuittingConnection() override;

    void handleKeyEvent(QKeyEvent *event) override;
    void handleLocalClipboardChanged(const QMimeData *data) override;

private:
    void asyncConnect();

    HostSettings m_hostSettings;
    QImage m_framebuffer;
};

#endif // TESTCONNECTION_H
