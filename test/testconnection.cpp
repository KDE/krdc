/*
    SPDX-FileCopyrightText: 2008 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "testconnection.h"

#include <QRegion>
#include <QTimer>

TestConnection::TestConnection(const KConfigGroup &configGroup)
    : m_hostSettings(configGroup)
{
}

QSize TestConnection::framebufferSize() const
{
    return m_framebuffer.size();
}

void TestConnection::withFramebuffer(const std::function<void(const QImage &)> &use)
{
    if (!m_framebuffer.isNull()) {
        use(m_framebuffer);
    }
}

void TestConnection::handleKeyEvent(QKeyEvent * /*event*/)
{
}

void TestConnection::sendMouseEvent(QMouseEvent * /*event*/)
{
}

void TestConnection::sendWheelEvent(QWheelEvent * /*event*/)
{
}

void TestConnection::asyncConnect()
{
    m_framebuffer = QImage(640, 480, QImage::Format_RGB32);
    m_framebuffer.fill(Qt::yellow);

    setStatus(Connected);
    Q_EMIT framebufferResized();
    Q_EMIT framebufferUpdated(m_framebuffer.rect());
}

bool TestConnection::startConnection()
{
    setStatus(Connecting);
    // call it async in order to simulate real world behavior
    QTimer::singleShot(1000, this, &TestConnection::asyncConnect);
    return true;
}

HostSettings *TestConnection::hostSettings()
{
    return &m_hostSettings;
}

void TestConnection::startQuittingConnection()
{
}

void TestConnection::handleLocalClipboardChanged(const QMimeData * /*data*/)
{
}
