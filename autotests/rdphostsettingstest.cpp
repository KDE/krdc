/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "hostsettingsdialog.h"
#include "remoteviewfactory.h"

#include <KConfig>
#include <KConfigGroup>
#include <KPluginFactory>
#include <KPluginMetaData>

#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLineEdit>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <algorithm>
#include <functional>
#include <memory>

using namespace Qt::StringLiterals;

class RdpHostSettingsTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void init();

    void gatewayNeedsAddress();
    void savedGatewayWithoutAddress();

private:
    bool showDialog(const std::function<void(QDialog *dialog, QPushButton *acceptButton)> &user);

    RemoteViewFactory *m_factory = nullptr;
    KConfig m_config{QString(), KConfig::SimpleConfig}; // In memory
    KConfigGroup m_host;
};

void RdpHostSettingsTest::initTestCase()
{
    const auto result = KPluginFactory::instantiatePlugin<RemoteViewFactory>(KPluginMetaData(QStringLiteral(RDP_PLUGIN_FILE)), this);
    QVERIFY2(result, qPrintable(result.errorText));
    m_factory = result.plugin;
}

void RdpHostSettingsTest::init()
{
    m_config.deleteGroup(u"host"_s);
    m_host = m_config.group(u"host"_s);
    m_host.writeEntry("useGateway", true);
}

// Returns whether the dialog was accepted. It is canceled if still open after @p user.
bool RdpHostSettingsTest::showDialog(const std::function<void(QDialog *dialog, QPushButton *acceptButton)> &user)
{
    QTimer::singleShot(0, this, [&user] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog) {
            qFatal("The dialog is not shown");
        }
        user(dialog, dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok));
        if (dialog->isVisible()) {
            dialog->reject();
        }
    });
    const std::unique_ptr<HostSettingsDialog> settings(m_factory->createHostSettingsDialog(m_host, nullptr));
    return settings->showDialog(nullptr);
}

// The connection would silently not use the gateway
void RdpHostSettingsTest::gatewayNeedsAddress()
{
    const QString gateway = u"gateway.invalid"_s;
    m_host.writeEntry("gatewayServer", gateway);

    showDialog([&gateway](const QDialog *dialog, const QPushButton *acceptButton) {
        const auto fields = dialog->findChildren<QLineEdit *>();
        const auto address = std::find_if(fields.cbegin(), fields.cend(), [&gateway](const QLineEdit *field) {
            return field->text() == gateway;
        });
        QVERIFY(address != fields.cend());
        QVERIFY(acceptButton->isEnabled());

        (*address)->setText(u"  "_s);
        QVERIFY(!acceptButton->isEnabled());

        (*address)->setText(gateway);
        QVERIFY(acceptButton->isEnabled());
    });
}

// Older versions saved such hosts. Their other settings must stay editable.
void RdpHostSettingsTest::savedGatewayWithoutAddress()
{
    const bool accepted = showDialog([](QDialog *, QPushButton *acceptButton) {
        acceptButton->click();
    });

    QVERIFY(accepted);
    QCOMPARE(m_host.readEntry("useGateway", true), false);
}

int main(int argc, char *argv[])
{
    QTemporaryDir home;
    for (const char *variable : {"HOME", "XDG_CONFIG_HOME", "XDG_CONFIG_DIRS", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR"}) {
        qputenv(variable, QFile::encodeName(home.path()));
    }
    qputenv("DBUS_SESSION_BUS_ADDRESS", "disabled:");
    qputenv("QT_QPA_PLATFORM", "offscreen");

    QApplication app(argc, argv);
    RdpHostSettingsTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "rdphostsettingstest.moc"
