/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2009-2010 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef CONNECTIONOPENER_H
#define CONNECTIONOPENER_H

#include "remoteviewfactory.h"

#include <QString>
#include <QUrl>

#include <memory>
#include <optional>

class ProtocolPlugins;

/** What to connect to. */
struct Connection {
    QUrl url;
    /** What the file that names the connection says, if it was opened from one. */
    RemoteViewFactory::ConnectionFile file;
    /** Whether the user already accepted what the file asks for, when its tab connected before. */
    bool fileAccepted = false;
    /** The name shown instead of the address, if any. */
    QString name;
    /** Whether the user changed the name while opening the connection. */
    bool renamed = false;
};

/** Turns an address or a connection file into a view that is ready to start, asking the user what it needs to know. */
class ConnectionOpener
{
public:
    /** @p window is the parent of the views and dialogs. */
    ConnectionOpener(const ProtocolPlugins *plugins, QWidget *window);

    /**
     * Finds what to connect to at @p url, which can be a connection file. Tells the user if it is
     * damaged or not a valid address, which @p enteredText shows as the user knows it.
     */
    std::optional<Connection> resolve(const QUrl &url, const QString &enteredText) const;
    /**
     * Creates the view of @p connection with the settings of its host, which the user can change
     * first if @p promptForSettings is true. Returns null if the user canceled or was told why
     * the connection cannot be opened.
     */
    std::unique_ptr<RemoteView> createView(Connection &connection, bool promptForSettings) const;

private:
    /** Returns false if the user canceled. */
    bool promptForHostSettings(RemoteViewFactory *factory, const KConfigGroup &configGroup, Connection &connection) const;

    const ProtocolPlugins *m_plugins;
    QWidget *m_window;
};

#endif
