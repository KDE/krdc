/*
    SPDX-FileCopyrightText: 2008 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "vncviewfactory.h"
#include "vncconnection.h"
#include "vnchostsettingsdialog.h"
#include "vncview.h"

#include <KPluginFactory>

K_PLUGIN_CLASS_WITH_JSON(VncViewFactory, "krdc_vnc.json")

VncViewFactory::VncViewFactory(QObject *parent, const QVariantList & /*args*/)
    : RemoteViewFactory(parent)
{
}

bool VncViewFactory::supportsUrl(const QUrl &url) const
{
    return (url.scheme().compare(QLatin1String("vnc"), Qt::CaseInsensitive) == 0);
}

RemoteConnection *VncViewFactory::createConnection(const QUrl &url, KConfigGroup configGroup)
{
    return new VncConnection(url, configGroup);
}

RemoteView *VncViewFactory::createView(RemoteConnection *connection, QWidget *parent) const
{
    return new VncView(static_cast<VncConnection *>(connection), parent);
}

HostSettingsDialog *VncViewFactory::createHostSettingsDialog(KConfigGroup configGroup, QWidget *parent)
{
    return new VncHostSettingsDialog(configGroup, parent);
}

QString VncViewFactory::scheme() const
{
    return QStringLiteral("vnc");
}

#include "vncviewfactory.moc"
