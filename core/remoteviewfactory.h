/*
    SPDX-FileCopyrightText: 2008 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef REMOTEVIEWFACTORY_H
#define REMOTEVIEWFACTORY_H

#include "krdccore_export.h"
#include "remoteview.h"

#include <KConfigGroup>
#include <KPluginFactory>

#include <QHash>

class HostSettingsDialog;

/**
 * Factory to be implemented by any plugin.
 */
class KRDCCORE_EXPORT RemoteViewFactory : public QObject
{
    Q_OBJECT

public:
    struct ConnectionFile {
        /**
         * The connection that the file describes. Invalid if the plugin cannot load the file.
         */
        QUrl url;
        /**
         * The settings in the file, for importFileSettings(). The plugin defines the keys.
         */
        QHash<QString, QString> settings;
    };

    /**
     * Deconstructor.
     */
    ~RemoteViewFactory() override;

    /**
     * Returns true if the provided @p url is supported by the current plugin.
     */
    virtual bool supportsUrl(const QUrl &url) const = 0;

    /**
     * Tries to load connection parameters from the file at @p url.
     */
    virtual ConnectionFile loadConnectionFile(const QUrl &url) const;

    /**
     * Returns a new connection to @p url, which is not started yet.
     */
    virtual RemoteConnection *createConnection(const QUrl &url, KConfigGroup configGroup) = 0;

    /**
     * Returns a new view of @p connection, which has to be from this factory's createConnection().
     * The view takes ownership of it. The default implementation returns a plain RemoteView.
     */
    virtual RemoteView *createView(RemoteConnection *connection, QWidget *parent) const;

    /**
     * Returns a new settings dialog for the host of @p configGroup, or nullptr if the plugin has none.
     */
    virtual HostSettingsDialog *createHostSettingsDialog(KConfigGroup configGroup, QWidget *parent) = 0;

    /**
     * Returns the supported scheme.
     * @see QUrl::scheme()
     */
    virtual QString scheme() const = 0;

    /**
     * Imports @p settings, from the ConnectionFile that loadConnectionFile() returned, into
     * @p configGroup, the settings of the host that it names.
     * The file is untrusted, so ask the user before importing a setting that is not safe for any
     * file to set, with @p parent as the parent of the dialog.
     * @p previouslyAccepted is true when retrying with the same file settings held by an
     * existing tab, where the user already accepted any prompts.
     * Returns false if the connection should not go ahead.
     */
    virtual bool importFileSettings(const QHash<QString, QString> &settings, KConfigGroup configGroup, QWidget *parent, bool previouslyAccepted) const;

protected:
    /**
     * Protected constructor so it cannot be instantiated.
     */
    RemoteViewFactory(QObject *parent = nullptr);
};

#endif // REMOTEVIEWFACTORY_H
