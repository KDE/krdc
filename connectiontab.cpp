/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "connectiontab.h"
#include "connectionstatuswidget.h"
#include "hostsettings.h"
#include "settings.h"

#include <QStyle>

#include <algorithm>
#include <cstdlib>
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
    // The remote resolution can change
    view->installEventFilter(this);

    bool sshTunnel = false;
#ifdef USE_SSH_TUNNEL
    sshTunnel = view->hostSettings()->useSshTunnel();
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

void ConnectionTab::setFit(HostSettings::Fit value)
{
    m_fit = value;
    // The fitted side never needs a scroll bar
    setHorizontalScrollBarPolicy(m_fit == HostSettings::Fit::Width ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
    setVerticalScrollBarPolicy(m_fit == HostSettings::Fit::Height ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
    applyFit();
}

HostSettings::Fit ConnectionTab::fit() const
{
    return m_fit;
}

void ConnectionTab::applyFit()
{
    if (m_fit == HostSettings::Fit::None || !m_view || m_view->scaling() || m_view->size().isEmpty()) {
        return;
    }

    const bool fitWidth = m_fit == HostSettings::Fit::Width;
    const QSizeF actualSize = QSizeF(m_view->size()) / m_view->zoomFactor();
    const QSize area = maximumViewportSize();
    const qreal side = fitWidth ? actualSize.width() : actualSize.height();
    const qreal otherSide = fitWidth ? actualSize.height() : actualSize.width();
    qreal available = fitWidth ? area.width() : area.height();
    const qreal fitBoth = (fitWidth ? area.height() : area.width()) * side / otherSide;
    // Leave room for the other scroll bar, unless shrinking that far makes both sides fit
    if (fitBoth < available) {
        available = std::max(fitBoth, available - style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, this));
    }
    // Backends round the size
    if (available <= 0 || std::abs((fitWidth ? m_view->width() : m_view->height()) - available) <= 1) {
        return;
    }
    m_view->setZoomFactor(available / side);
}

bool ConnectionTab::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_view && event->type() == QEvent::Resize && m_fit != HostSettings::Fit::None) {
        QMetaObject::invokeMethod(this, &ConnectionTab::applyFit, Qt::QueuedConnection);
    }
    return QScrollArea::eventFilter(watched, event);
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
    applyFit();
}

// QScrollArea would scroll to the view, which centers it when the tab is hidden while it has focus.
bool ConnectionTab::focusNextPrevChild(bool next)
{
    return QWidget::focusNextPrevChild(next);
}
