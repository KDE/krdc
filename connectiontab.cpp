/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "connectiontab.h"
#include "connectionstatuswidget.h"

ConnectionTab::ConnectionTab(QWidget *parent)
    : QScrollArea(parent)
{
    viewport()->setBackgroundRole(QPalette::Base);
}

void ConnectionTab::setBackgroundColor(const QColor &color)
{
    QPalette palette;
    palette.setColor(QPalette::Base, color);
    viewport()->setPalette(palette);
}

void ConnectionTab::setStatusWidget(ConnectionStatusWidget *statusWidget)
{
    m_statusWidget = statusWidget;
    m_statusWidget->setGeometry(rect());
    m_statusWidget->raise();
}

ConnectionStatusWidget *ConnectionTab::statusWidget() const
{
    return m_statusWidget;
}

void ConnectionTab::resizeEvent(QResizeEvent *event)
{
    QScrollArea::resizeEvent(event);
    if (m_statusWidget) {
        m_statusWidget->setGeometry(rect());
    }
    Q_EMIT resized(width() - 2 * frameWidth(), height() - 2 * frameWidth());
}

// QScrollArea would scroll to the view, which centers it when the tab is hidden while it has focus.
bool ConnectionTab::focusNextPrevChild(bool next)
{
    return QWidget::focusNextPrevChild(next);
}
