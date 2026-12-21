/*
    SPDX-FileCopyrightText: 2008 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef TESTVIEW_H
#define TESTVIEW_H

#include "hostsettings.h"
#include "remoteview.h"

#include <KConfigGroup>

#include <memory>

class TestView : public RemoteView
{
    Q_OBJECT

public:
    explicit TestView(QWidget *parent = nullptr, const QUrl &url = QUrl(), KConfigGroup configGroup = KConfigGroup());

    QSize framebufferSize() override;
    QSize sizeHint() const override;

    bool isQuitting() const override;
    HostSettings *hostSettings() override;

protected:
    bool startConnection() override;
    void startQuittingConnection() override;

    void handleKeyEvent(QKeyEvent *event) override;
    void handleWheelEvent(QWheelEvent *event) override;
    void handleMouseEvent(QMouseEvent *event) override;
    void handleLocalClipboardChanged(const QMimeData *data) override;

private:
    std::unique_ptr<HostSettings> m_hostSettings;

private Q_SLOTS:
    void asyncConnect();
};

#endif // TESTVIEW_H
