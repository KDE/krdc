/*
    SPDX-FileCopyrightText: 2008 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "remoteviewfactory.h"

RemoteViewFactory::RemoteViewFactory(QObject *parent)
    : QObject(parent)
{
}

RemoteViewFactory::~RemoteViewFactory() = default;

RemoteViewFactory::ConnectionFile RemoteViewFactory::loadConnectionFile(const QUrl & /*url*/) const
{
    return {};
}

bool RemoteViewFactory::importFileSettings(const QHash<QString, QString> & /*settings*/,
                                           KConfigGroup /*configGroup*/, // NOLINT(performance-unnecessary-value-param): overrides write to their copy
                                           QWidget * /*parent*/,
                                           bool /*previouslyAccepted*/) const
{
    return true;
}

RemoteView *RemoteViewFactory::createView(RemoteConnection *connection, QWidget *parent) const
{
    return new RemoteView(connection, parent);
}
