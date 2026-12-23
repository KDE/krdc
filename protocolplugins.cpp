/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2009-2010 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "protocolplugins.h"
#include "krdc_debug.h"

#include <KPluginMetaData>
#include <KSharedConfig>

#include <algorithm>

void ProtocolPlugins::load()
{
    const QList<KPluginMetaData> offers = KPluginMetaData::findPlugins(QStringLiteral("krdc"));
    const KConfigGroup conf = KSharedConfig::openConfig()->group(QStringLiteral("Plugins"));

    m_enabled.clear();
    for (const KPluginMetaData &plugin : offers) {
        if (!plugin.isEnabled(conf)) {
            continue;
        }

        RemoteViewFactory *&factory = m_loaded[plugin.pluginId()];
        if (!factory) {
            factory = KPluginFactory::instantiatePlugin<RemoteViewFactory>(plugin).plugin;
        }
        if (factory) {
            m_enabled.insert(plugin.value(QStringLiteral("X-KDE-KRDC-Sorting"), 0), factory);
        }
    }
}

RemoteViewFactory *ProtocolPlugins::find(const QUrl &url) const
{
    const auto it = std::find_if(m_enabled.cbegin(), m_enabled.cend(), [&url](const RemoteViewFactory *factory) {
        return factory->supportsUrl(url);
    });
    return it != m_enabled.cend() ? *it : nullptr;
}

QStringList ProtocolPlugins::schemes() const
{
    QStringList schemes;
    for (const RemoteViewFactory *factory : m_enabled) {
        schemes << factory->scheme();
    }
    return schemes;
}

RemoteViewFactory::ConnectionFile ProtocolPlugins::loadConnectionFile(const QUrl &file) const
{
    for (const RemoteViewFactory *factory : m_enabled) {
        const RemoteViewFactory::ConnectionFile connectionFile = factory->loadConnectionFile(file);
        if (connectionFile.url.isValid()) {
            qCDebug(KRDC) << "Loaded file (" << file.path() << ") resulted in url (" << connectionFile.url << ") using " << factory->metaObject()->className();
            return connectionFile;
        }
    }
    return {};
}
