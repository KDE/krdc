/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "connectiontab.h"
#include "connectionstatuswidget.h"
#include "hostsettings.h"
#include "krdc_debug.h"
#include "settings.h"

#include <KLocalizedString>

#include <QScrollBar>
#include <QStyle>
#include <QTimer>

#include <algorithm>
#include <cstdlib>
#include <utility>

static ConnectionError unexplainedDisconnect(bool wasConnected)
{
    if (wasConnected) {
        return ConnectionError::create(ConnectionError::Stage::SessionEnded, i18nc("@label", "The remote computer may have shut down or restarted."));
    }

    ConnectionError error = ConnectionError::create(ConnectionError::Stage::Unknown);
    error.title = i18nc("@title connection error", "Closed before the session started");
    return error;
}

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
    sshTunnel = view->connection()->hostSettings()->useSshTunnel();
#endif
    m_statusWidget = new ConnectionStatusWidget(url, sshTunnel, this);
    m_statusWidget->setGeometry(rect());
    m_statusWidget->raise();
    connectStatusWidget();

    connect(view->connection(), &RemoteConnection::statusChanged, this, &ConnectionTab::updateStatus);
    connect(view->connection(), &RemoteConnection::disconnected, this, &ConnectionTab::handleDisconnected);
    connect(view->connection(), &RemoteConnection::connectionError, this, &ConnectionTab::showError);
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

void ConnectionTab::connectStatusWidget()
{
    connect(m_statusWidget, &ConnectionStatusWidget::cancelRequested, this, &ConnectionTab::closeRequested);
    connect(m_statusWidget, &ConnectionStatusWidget::closeRequested, this, &ConnectionTab::closeRequested);
    connect(m_statusWidget, &ConnectionStatusWidget::retryRequested, this, [this]() {
        const bool promptForSettings = !m_statusWidget->sessionDisconnected();
        Q_EMIT reconnectRequested(promptForSettings, 0);
    });
    connect(m_statusWidget, &ConnectionStatusWidget::autoReconnectRequested, this, [this]() {
        Q_EMIT reconnectRequested(false, m_statusWidget->reconnectAttempt() + 1);
    });
}

void ConnectionTab::updateStatus(RemoteConnection::RemoteStatus status)
{
    qCDebug(KRDC) << status;

    // handleDisconnected() deals with the end of the connection
    if (!m_view || status == RemoteConnection::Disconnecting || status == RemoteConnection::Disconnected) {
        return;
    }

    m_statusWidget->setStatus(status);
    if (status == RemoteConnection::Connected) {
        // Even after a non-fatal error: the session continued.
        if (m_statusWidget->isAncestorOf(window()->focusWidget())) {
            m_view->setFocus(Qt::OtherFocusReason);
        }
        m_statusWidget->hide();
    }
    Q_EMIT statusChanged(status);
}

void ConnectionTab::showError(const ConnectionError &error)
{
    // Only the first fatal error is the cause; the rest come from tearing down.
    if (!m_view || m_statusWidget->hasFatalError() || m_view->connection()->canceledByUser()) {
        qCDebug(KRDC) << "Ignoring error" << error.title << error.message;
        return;
    }

    const QWidget *focus = window()->focusWidget();
    const bool hadFocus = isAncestorOf(focus);
    m_statusWidget->show();
    m_statusWidget->raise();
    m_statusWidget->setError(error);
    if (hadFocus) {
        focusContent(Qt::OtherFocusReason);
    }
    Q_EMIT errorShown();

    if (error.fatal) {
        // Not inside the backend's signal emission.
        QTimer::singleShot(0, this, &ConnectionTab::detachView);
    }
}

void ConnectionTab::handleDisconnected()
{
    qCDebug(KRDC);

    if (m_statusWidget->hasFatalError()) {
        detachView();
    } else if (m_view) {
        // The backend's reason may arrive just after, so wait one pass.
        QTimer::singleShot(0, this, &ConnectionTab::explainDisconnect);
    }
}

void ConnectionTab::explainDisconnect()
{
    if (!m_view || m_statusWidget->hasFatalError()) {
        return;
    }
    if (m_view->connection()->canceledByUser()) {
        Q_EMIT closeRequested();
        return;
    }
    // A non-fatal error shown during setup explains it, unless the session connected since.
    if (m_statusWidget->hasError() && !m_statusWidget->wasConnected()) {
        m_statusWidget->show();
        detachView();
        return;
    }
    showError(unexplainedDisconnect(m_statusWidget->wasConnected()));
}

void ConnectionTab::detachView()
{
    RemoteView *view = m_view;
    if (!view) {
        return;
    }

    m_view = nullptr; // ignores its later signals
    view->connection()->startQuitting();
    // Before connectionEnded(), as leaving full screen can resize the tab.
    takeWidget();
    view->deleteLater();
    // QScrollArea keeps them for the size of the view.
    horizontalScrollBar()->setRange(0, 0);
    verticalScrollBar()->setRange(0, 0);
    Q_EMIT connectionEnded();
}

void ConnectionTab::focusContent(Qt::FocusReason reason)
{
    if (m_statusWidget->isVisible()) {
        m_statusWidget->setFocus(reason);
    } else if (m_view) {
        m_view->setFocus(reason);
    }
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
