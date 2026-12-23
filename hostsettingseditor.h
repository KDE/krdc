/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2009-2010 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef HOSTSETTINGSEDITOR_H
#define HOSTSETTINGSEDITOR_H

#include <KConfigGroup>

#include <QObject>
#include <QUrl>

class BookmarkStore;
class ProtocolPlugins;

/** Finds the saved settings of a host, and shows the dialog of its plugin to edit them. */
class HostSettingsEditor : public QObject
{
    Q_OBJECT
public:
    HostSettingsEditor(const ProtocolPlugins *plugins, BookmarkStore *bookmarks, QObject *parent = nullptr);

    static KConfigGroup configGroup(const QUrl &url);

    /**
     * Edits and saves the settings of @p url, for the caller to apply by reconnecting: emits no signal.
     * Returns false if the user canceled or no plugin handles it.
     */
    bool editForReconnect(const QUrl &url, QWidget *parent) const;
    /**
     * Edits the settings of @p url, and the name and address of its bookmark if it has one.
     * @p bookmarkAddress, a KBookmark::address(), selects one of several bookmarks.
     */
    void editConnection(const QString &url, bool connected, QWidget *parent, const QString &bookmarkAddress = {});
    /** Edits the settings group named @p host. */
    void editHost(const QString &host, bool connected, QWidget *parent);

Q_SIGNALS:
    /** editConnection() or editHost() changed the settings of @p url. They are not on disk yet. */
    void settingsChanged(const QString &url);
    /** editConnection() moved the settings of a host to a new address. */
    void settingsMoved();

private:
    const ProtocolPlugins *m_plugins;
    BookmarkStore *m_bookmarks;
};

#endif
