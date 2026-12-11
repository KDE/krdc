/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef CONNECTIONTAB_H
#define CONNECTIONTAB_H

#include "hostsettings.h"
#include "remoteviewfactory.h"

#include <QScrollArea>
#include <QUrl>

class ConnectionStatusWidget;

/**
 * The page of a connection in the tab widget. It shows one remote view, and stays after the
 * view is gone to show why. Reconnecting opens a new tab in its place.
 */
class ConnectionTab : public QScrollArea
{
    Q_OBJECT
public:
    /** @p connectionFile is the file the connection was opened from, if any. */
    ConnectionTab(RemoteView *view, const QUrl &url, const RemoteViewFactory::ConnectionFile &connectionFile, QWidget *parent);
    ~ConnectionTab() override;

    /** The view while its connection is open or opening, or null once it was released. */
    RemoteView *view() const;
    /** Forgets the view, so that its later signals are ignored. Call before quitting it. */
    RemoteView *releaseView();

    /** The address the connection was opened with, which names the host's settings group. The view's can change on login. */
    QUrl url() const;
    /** Only kept here, so that only reconnecting in this tab can use the file's details again. */
    RemoteViewFactory::ConnectionFile connectionFile() const;

    /** Connection progress and errors, shown over the remote view. */
    ConnectionStatusWidget *statusWidget() const;

    void setBackgroundColor(const QColor &color);

    /** Keeps the view's zoom fitting the width or height of the tab while it is not scaling. */
    void setFit(HostSettings::Fit value);
    HostSettings::Fit fit() const;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    bool focusNextPrevChild(bool next) override;

private:
    void applyFit();

    RemoteView *m_view;
    const QUrl m_url;
    const RemoteViewFactory::ConnectionFile m_connectionFile;
    ConnectionStatusWidget *m_statusWidget = nullptr;
    HostSettings::Fit m_fit = HostSettings::Fit::None;
};

#endif
