/*
    SPDX-FileCopyrightText: 2008 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef VNCVIEWFACTORY_H
#define VNCVIEWFACTORY_H

#include "remoteviewfactory.h"
#include "vncpreferences.h"

class VncViewFactory : public RemoteViewFactory
{
    Q_OBJECT

public:
    explicit VncViewFactory(QObject *parent, const QVariantList &args);

    bool supportsUrl(const QUrl &url) const override;

    RemoteConnection *createConnection(const QUrl &url, KConfigGroup configGroup) override;

    RemoteView *createView(RemoteConnection *connection, QWidget *parent) const override;

    HostSettingsDialog *createHostSettingsDialog(KConfigGroup configGroup, QWidget *parent) override;

    QString scheme() const override;
};

#endif // VNCVIEWFACTORY_H
