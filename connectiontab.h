/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef CONNECTIONTAB_H
#define CONNECTIONTAB_H

#include <QScrollArea>

class ConnectionStatusWidget;
class RemoteView;

/**
 * The page of a connection in the tab widget. It shows one remote view, and stays after the
 * view is gone to show why. Reconnecting opens a new tab in its place.
 */
class ConnectionTab : public QScrollArea
{
    Q_OBJECT
public:
    ConnectionTab(RemoteView *view, QWidget *parent);
    ~ConnectionTab() override;

    /** The view while its connection is open or opening, or null once it was released. */
    RemoteView *view() const;
    /** Forgets the view, so that its later signals are ignored. Call before quitting it. */
    RemoteView *releaseView();

    void setBackgroundColor(const QColor &color);

    /** Connection progress and errors, shown over the remote view. */
    void setStatusWidget(ConnectionStatusWidget *statusWidget);
    ConnectionStatusWidget *statusWidget() const;

protected:
    void resizeEvent(QResizeEvent *event) override;
    bool focusNextPrevChild(bool next) override;

private:
    RemoteView *m_view;
    ConnectionStatusWidget *m_statusWidget = nullptr;
};

#endif
