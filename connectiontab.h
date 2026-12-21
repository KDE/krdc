/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef CONNECTIONTAB_H
#define CONNECTIONTAB_H

#include <QScrollArea>

class ConnectionStatusWidget;

/**
 * The page of a connection in the tab widget.
 */
class ConnectionTab : public QScrollArea
{
    Q_OBJECT
public:
    explicit ConnectionTab(QWidget *parent);

    void setBackgroundColor(const QColor &color);

    /** Connection progress and errors, shown over the remote view. */
    void setStatusWidget(ConnectionStatusWidget *statusWidget);
    ConnectionStatusWidget *statusWidget() const;

Q_SIGNALS:
    void resized(int w, int h);

protected:
    void resizeEvent(QResizeEvent *event) override;
    bool focusNextPrevChild(bool next) override;

private:
    ConnectionStatusWidget *m_statusWidget = nullptr;
};

#endif
