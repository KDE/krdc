/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2009-2010 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef PROTOCOLPLUGINS_H
#define PROTOCOLPLUGINS_H

#include "remoteviewfactory.h"

#include <QHash>
#include <QMap>
#include <QStringList>

/** The enabled protocol plugins, in the order they are tried. */
class ProtocolPlugins
{
public:
    /** Loads the enabled plugins. Call again when the user enabled or disabled some. */
    void load();

    /** The plugin that handles @p url, or null if there is none. */
    RemoteViewFactory *find(const QUrl &url) const;
    QStringList schemes() const;
    /** Loads @p file with the first plugin that can. The URL of the result is invalid if none can. */
    RemoteViewFactory::ConnectionFile loadConnectionFile(const QUrl &file) const;

private:
    QMap<int, RemoteViewFactory *> m_enabled; // by sorting value
    // Instantiated factories by plugin id, kept when disabled so open views stay valid
    QHash<QString, RemoteViewFactory *> m_loaded;
};

#endif
