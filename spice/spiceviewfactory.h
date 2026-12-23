/*
    SPDX-FileCopyrightText: 2024 KRDC Contributors

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef SPICEVIEWFACTORY_H
#define SPICEVIEWFACTORY_H

#include "remoteviewfactory.h"
#include "spiceconnection.h"
#include "spicepreferences.h"

#include <QHash>

#include <optional>

class SpiceViewFactory : public RemoteViewFactory
{
    Q_OBJECT

public:
    explicit SpiceViewFactory(QObject *parent, const QVariantList &args);

    bool supportsUrl(const QUrl &url) const override;

    ConnectionFile loadConnectionFile(const QUrl &url) const override;

    bool importFileSettings(const QHash<QString, QString> &entries, KConfigGroup configGroup, QWidget *parent, bool previouslyAccepted) const override;

    RemoteConnection *createConnection(const QUrl &url, KConfigGroup configGroup) override;

    RemoteView *createView(RemoteConnection *connection, QWidget *parent) const override;

    HostSettingsDialog *createHostSettingsDialog(KConfigGroup configGroup, QWidget *parent) override;

    QString scheme() const override;

private:
    // The connection that importFileSettings() accepted, for the createConnection() that follows it.
    mutable std::optional<SpiceFileConnection> m_acceptedConnection;
};

#endif // SPICEVIEWFACTORY_H
