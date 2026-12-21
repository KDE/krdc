/*
    SPDX-FileCopyrightText: 2008 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "testviewfactory.h"
#include "hostsettingsdialog.h"

class TestHostSettingsDialog : public HostSettingsDialog
{
    Q_OBJECT
public:
    explicit TestHostSettingsDialog(const KConfigGroup &configGroup, QObject *parent = nullptr)
        : HostSettingsDialog(parent)
        , m_settings(configGroup)
    {
    }

protected:
    HostSettings &settings() override
    {
        return m_settings;
    }
    QWidget *createProtocolSpecificConfigPage(QWidget *) override
    {
        return nullptr;
    }

private:
    HostSettings m_settings;
};

K_PLUGIN_CLASS_WITH_JSON(TestViewFactory, "krdc_test.json")

TestViewFactory::TestViewFactory(QObject *parent, const QVariantList &args)
    : RemoteViewFactory(parent)
{
    Q_UNUSED(args);
}

TestViewFactory::~TestViewFactory()
{
}

bool TestViewFactory::supportsUrl(const QUrl &url) const
{
    return (url.scheme().compare(QLatin1String("test"), Qt::CaseInsensitive) == 0);
}

RemoteView *TestViewFactory::createView(QWidget *parent, const QUrl &url, KConfigGroup configGroup)
{
    return new TestView(parent, url, configGroup);
}

HostSettingsDialog *TestViewFactory::createHostSettingsDialog(KConfigGroup configGroup, QWidget *parent)
{
    return new TestHostSettingsDialog(configGroup, parent);
}

QString TestViewFactory::scheme() const
{
    return QLatin1String("test");
}

#include "testviewfactory.moc"
