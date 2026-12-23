/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2009-2010 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "connectionopener.h"
#include "hostsettings.h"
#include "hostsettingsdialog.h"
#include "hostsettingseditor.h"
#include "krdc_debug.h"
#include "protocolplugins.h"

#include <KLocalizedString>
#include <KMessageBox>

static bool isValidAddress(const QUrl &url)
{
    const bool hasServer = !url.host().isEmpty() || url.port() >= 0;
    const bool hasPath = !url.path().isEmpty() && url.path() != QStringLiteral("/");
    return url.isValid() && hasServer && !hasPath;
}

ConnectionOpener::ConnectionOpener(const ProtocolPlugins *plugins, QWidget *window)
    : m_plugins(plugins)
    , m_window(window)
{
}

std::optional<Connection> ConnectionOpener::resolve(const QUrl &url, const QString &enteredText) const
{
    Connection connection;
    connection.url = url;
    if (url.isLocalFile()) {
        connection.file = m_plugins->loadConnectionFile(url);
        connection.url = connection.file.url;
        if (!connection.url.isValid()) {
            KMessageBox::error(
                m_window,
                i18n("Unable to load connection data from “%1”.\nThe file may be damaged, or it is in a format KRDC does not support.", url.toLocalFile()),
                i18n("Load failed"));
            return std::nullopt;
        }
    }

    if (!isValidAddress(connection.url)) {
        KMessageBox::error(m_window,
                           i18n("“%1” is not a valid address.\n\nUse the form [username@]host[:port], for example: user@192.168.1.10:5900", enteredText),
                           i18n("Malformed URL"));
        return std::nullopt;
    }
    return connection;
}

std::unique_ptr<RemoteView> ConnectionOpener::createView(Connection &connection, bool promptForSettings) const
{
    RemoteViewFactory *factory = m_plugins->find(connection.url);
    if (!factory) {
        KMessageBox::error(m_window,
                           i18n("No installed plugin can handle the “%1” protocol.\nSupported protocols: %2",
                                connection.url.scheme(),
                                m_plugins->schemes().join(QStringLiteral(", "))),
                           i18n("Unusable URL"));
        return nullptr;
    }

    KConfigGroup configGroup = HostSettingsEditor::configGroup(connection.url);
    const bool fromFile = connection.file.url.isValid();
    const bool newHostFromFile = fromFile && !configGroup.exists();
    if (fromFile && !factory->importFileSettings(connection.file.settings, configGroup, m_window, connection.fileAccepted)) {
        return nullptr;
    }

    // Before the dialog, as the plugin may keep what the user accepted from the file for its next view
    std::unique_ptr<RemoteView> view(factory->createView(factory->createConnection(connection.url, configGroup), m_window));
    qCDebug(KRDC) << "Found plugin to handle url (" << connection.url.toDisplayString() << "): " << view->metaObject()->className();

    if (promptForSettings && !promptForHostSettings(factory, configGroup, connection)) {
        if (newHostFromFile) {
            configGroup.deleteGroup();
        }
        return nullptr;
    }

    const HostSettings *settings = view->connection()->hostSettings();
    view->showLocalCursor(settings->showLocalCursor() ? RemoteView::CursorOn : RemoteView::CursorOff);
    view->connection()->setViewOnly(settings->viewOnly());
    return view;
}

bool ConnectionOpener::promptForHostSettings(RemoteViewFactory *factory, const KConfigGroup &configGroup, Connection &connection) const
{
    const std::unique_ptr<HostSettingsDialog> dialog(factory->createHostSettingsDialog(configGroup, m_window));
    if (!dialog) {
        return true;
    }

    dialog->setConnectionName(connection.name);
    if (!dialog->showDialogIfNeeded(m_window)) {
        return false;
    }
    connection.renamed = dialog->connectionName() != connection.name;
    connection.name = dialog->connectionName();
    return true;
}
