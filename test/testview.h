/*
    SPDX-FileCopyrightText: 2008 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef TESTVIEW_H
#define TESTVIEW_H

#include "hostpreferences.h"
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

class TestHostPreferences : public HostPreferences
{
    Q_OBJECT
public:
    explicit TestHostPreferences(KConfigGroup configGroup, QObject *parent = nullptr)
        : HostPreferences(parent)
        , m_settings(configGroup)
    {
    }

protected:
    HostSettings &settings() override
    {
        return m_settings;
    }
    QWidget *createProtocolSpecificConfigPage(QWidget *) override
    {
        return nullptr;
    };

private:
    HostSettings m_settings;
};

#endif // TESTVIEW_H
