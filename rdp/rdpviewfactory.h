/*
    SPDX-FileCopyrightText: 2008 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef RDPVIEWFACTORY_H
#define RDPVIEWFACTORY_H

#include "remoteviewfactory.h"

#include "rdppreferences.h"
#include "rdpview.h"

class RdpViewFactory : public RemoteViewFactory
{
    Q_OBJECT

public:
    explicit RdpViewFactory(QObject *parent, const QVariantList &args);

    ~RdpViewFactory() override;

    bool supportsUrl(const QUrl &url) const override;

    ConnectionFile loadConnectionFile(const QUrl &url) const override;

    RemoteView *createView(QWidget *parent, const QUrl &url, KConfigGroup configGroup) override;

    HostSettingsDialog *createHostSettingsDialog(KConfigGroup configGroup, QWidget *parent) override;

    QString scheme() const override;

    bool importFileSettings(const QHash<QString, QString> &settings, KConfigGroup configGroup, QWidget *parent, bool previouslyAccepted) const override;
};

#endif // RDPVIEWFACTORY_H
