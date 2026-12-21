/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "connectiontab.h"
#include "connectionstatuswidget.h"
#include "hostpreferences.h"
#include "settings.h"

#include <utility>

ConnectionTab::ConnectionTab(RemoteView *view, const QUrl &url, const RemoteViewFactory::ConnectionFile &connectionFile, QWidget *parent)
    : QScrollArea(parent)
    , m_view(view)
    , m_url(url)
    , m_connectionFile(connectionFile)
{
    viewport()->setBackgroundRole(QPalette::Base);
    setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);
    setFrameStyle(QFrame::NoFrame);
    setBackgroundColor(Settings::backgroundColor());
    setWidget(view);

    bool sshTunnel = false;
#ifdef USE_SSH_TUNNEL
    sshTunnel = view->hostPreferences()->useSshTunnel();
#endif
    m_statusWidget = new ConnectionStatusWidget(url, sshTunnel, this);
    m_statusWidget->setGeometry(rect());
    m_statusWidget->raise();
}

ConnectionTab::~ConnectionTab()
{
    // Views can emit signals while they are deleted, and the receivers use this tab.
    delete widget();
}

RemoteView *ConnectionTab::view() const
{
    return m_view;
}

RemoteView *ConnectionTab::releaseView()
{
    return std::exchange(m_view, nullptr);
}

QUrl ConnectionTab::url() const
{
    return m_url;
}

RemoteViewFactory::ConnectionFile ConnectionTab::connectionFile() const
{
    return m_connectionFile;
}

ConnectionStatusWidget *ConnectionTab::statusWidget() const
{
    return m_statusWidget;
}

void ConnectionTab::setBackgroundColor(const QColor &color)
{
    QPalette palette;
    palette.setColor(QPalette::Base, color);
    viewport()->setPalette(palette);
}

void ConnectionTab::resizeEvent(QResizeEvent *event)
{
    QScrollArea::resizeEvent(event);
    if (m_statusWidget) {
        m_statusWidget->setGeometry(rect());
    }
    if (auto *view = qobject_cast<RemoteView *>(widget())) {
        view->scaleResize(width() - 2 * frameWidth(), height() - 2 * frameWidth());
    }
}

// QScrollArea would scroll to the view, which centers it when the tab is hidden while it has focus.
bool ConnectionTab::focusNextPrevChild(bool next)
{
    return QWidget::focusNextPrevChild(next);
}
