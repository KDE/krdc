/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2009-2010 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "hostsettingseditor.h"
#include "bookmarkstore.h"
#include "hostsettingsdialog.h"
#include "krdc_debug.h"
#include "protocolplugins.h"
#include "settings.h"

#include <KBookmarkManager>
#include <KLocalizedString>
#include <KMessageBox>

#include <memory>

static KConfigGroup hostsGroup()
{
    return Settings::self()->config()->group(QStringLiteral("hostpreferences"));
}

static std::unique_ptr<HostSettingsDialog> createDialog(RemoteViewFactory *factory, const KConfigGroup &group, QWidget *parent)
{
    if (!factory) {
        return nullptr;
    }

    std::unique_ptr<HostSettingsDialog> dialog(factory->createHostSettingsDialog(group, parent));
    if (dialog) {
        qCDebug(KRDC) << "Found plugin to handle url (" << group.name() << "): " << dialog->metaObject()->className();
    } else {
        qCDebug(KRDC) << "Found plugin to handle url (" << group.name() << "), but plugin does not provide a settings dialog";
    }
    return dialog;
}

static void showUnusableHost(QWidget *parent)
{
    KMessageBox::error(parent, i18n("The selected host cannot be handled."), i18n("Unusable URL"));
}

static void moveSettings(const QUrl &from, const QUrl &to)
{
    KConfigGroup oldGroup = HostSettingsEditor::configGroup(from);
    KConfigGroup newGroup = HostSettingsEditor::configGroup(to);
    oldGroup.copyTo(&newGroup);
    oldGroup.deleteGroup();
    Settings::self()->save();
}

HostSettingsEditor::HostSettingsEditor(const ProtocolPlugins *plugins, BookmarkStore *bookmarks, QObject *parent)
    : QObject(parent)
    , m_plugins(plugins)
    , m_bookmarks(bookmarks)
{
}

KConfigGroup HostSettingsEditor::configGroup(const QUrl &url)
{
    return hostsGroup().group(url.toDisplayString(QUrl::StripTrailingSlash));
}

bool HostSettingsEditor::editForReconnect(const QUrl &url, QWidget *parent) const
{
    const auto dialog = createDialog(m_plugins->find(url), configGroup(url), parent);
    if (!dialog || !dialog->showDialog(parent)) {
        return false;
    }
    Settings::self()->save();
    return true;
}

void HostSettingsEditor::editConnection(const QString &url, bool connected, QWidget *parent, const QString &bookmarkAddress)
{
    const QUrl oldUrl = QUrl::fromUserInput(url);
    const QString oldUrlString = oldUrl.toDisplayString(QUrl::StripTrailingSlash);
    const KBookmark bookmark = bookmarkAddress.isEmpty() ? m_bookmarks->find(oldUrlString) : m_bookmarks->manager()->findByAddress(bookmarkAddress);

    RemoteViewFactory *factory = m_plugins->find(oldUrl);
    const auto dialog = createDialog(factory, configGroup(oldUrl), parent);
    if (!dialog) {
        showUnusableHost(parent);
        return;
    }

    dialog->setShownWhileConnected(connected);
    if (!bookmark.isNull()) {
        dialog->setConnectionDetails(bookmark.fullText(), oldUrl);
    }
    if (!dialog->showDialog(parent)) {
        return;
    }
    if (bookmark.isNull()) {
        Q_EMIT settingsChanged(oldUrlString);
        return;
    }

    const QUrl newUrl = dialog->connectionUrl();
    if (!factory->supportsUrl(newUrl)) {
        Q_EMIT settingsChanged(oldUrlString);
        KMessageBox::error(parent, i18n("The entered address cannot be handled by this connection type."), i18n("Unusable URL"));
        return;
    }

    const bool moved = newUrl.toDisplayString(QUrl::StripTrailingSlash) != oldUrlString;
    if (moved) {
        moveSettings(oldUrl, newUrl);
    }
    // The address only now: it is a position, and the history can change while the dialog is open.
    m_bookmarks->update(bookmark.address(), dialog->connectionName(), newUrl);

    if (moved) {
        Q_EMIT settingsMoved();
    } else {
        Q_EMIT settingsChanged(oldUrlString);
    }
}

void HostSettingsEditor::editHost(const QString &host, bool connected, QWidget *parent)
{
    // Not configGroup(), as the name of an old group can differ from how its URL is written now
    const auto dialog = createDialog(m_plugins->find(QUrl(host)), hostsGroup().group(host), parent);
    if (!dialog) {
        showUnusableHost(parent);
        return;
    }

    dialog->setShownWhileConnected(connected);
    if (dialog->showDialog(parent)) {
        Q_EMIT settingsChanged(host);
    }
}
