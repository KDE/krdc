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

    void enterAddress_data();
    void enterAddress();
    void savedWithoutAddress_data();
    void savedWithoutAddress();
    void savedInvalidAddress();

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
    return settings->showDialogIfNeeded(nullptr);
}

static QLineEdit *findField(const QDialog *dialog, const QString &text)
{
    const auto fields = dialog->findChildren<QLineEdit *>();
    const auto field = std::find_if(fields.cbegin(), fields.cend(), [&text](const QLineEdit *candidate) {
        return candidate->text() == text;
    });
    return field == fields.cend() ? nullptr : *field;
}

void RdpHostSettingsTest::enterAddress_data()
{
    QTest::addColumn<QString>("option");
    QTest::addColumn<QString>("addressKey");
    QTest::addColumn<QString>("address");
    QTest::addColumn<bool>("accepted");

    const auto addGatewayRow = [](const char *name, const QString &address, bool accepted) {
        QTest::newRow(name) << u"useGateway"_s << u"gatewayServer"_s << address << accepted;
    };
    addGatewayRow("spaces only", u"  "_s, false);
    addGatewayRow("space inside", u"my gateway"_s, false);
    addGatewayRow("port too large", u"gateway:99999"_s, false);
    addGatewayRow("port 0", u"gateway:0"_s, false);
    addGatewayRow("name", u"gateway"_s, true);
    addGatewayRow("name and port", u"gateway.example:8443"_s, true);
    addGatewayRow("surrounding spaces", u" gateway.example:8443 "_s, true);
    addGatewayRow("IPv4", u"192.0.2.1"_s, true);
    addGatewayRow("bare IPv6", u"2001:db8::1"_s, true);
    addGatewayRow("IPv6 and port", u"[2001:db8::1]:8443"_s, true);

    const auto addProxyRow = [](const char *name, const QString &address, bool accepted) {
        QTest::newRow(name) << u"useProxy"_s << u"proxyHost"_s << address << accepted;
    };
    addProxyRow("proxy, spaces only", u"  "_s, false);
    addProxyRow("proxy, port too large", u"proxy:99999"_s, false);
    addProxyRow("proxy, name and port", u"proxy.example:3128"_s, true);
}

// The connection would silently not use the gateway or proxy
void RdpHostSettingsTest::enterAddress()
{
    QFETCH(const QString, option);
    QFETCH(const QString, addressKey);
    QFETCH(const QString, address);
    QFETCH(const bool, accepted);
    const QString savedAddress = u"saved.invalid"_s;
    m_host.writeEntry(option, true);
    m_host.writeEntry(addressKey, savedAddress);

    showDialog([&](const QDialog *dialog, const QPushButton *acceptButton) {
        QLineEdit *field = findField(dialog, savedAddress);
        QVERIFY(field);
        QVERIFY(acceptButton->isEnabled());

        field->clear();
        QVERIFY(!acceptButton->isEnabled());

        field->setText(address);
        QCOMPARE(acceptButton->isEnabled(), accepted);
    });
}

void RdpHostSettingsTest::savedWithoutAddress_data()
{
    QTest::addColumn<QString>("option");

    QTest::newRow("gateway") << u"useGateway"_s;
    QTest::newRow("proxy") << u"useProxy"_s;
}

// Older versions saved such hosts. Their other settings must stay editable.
void RdpHostSettingsTest::savedWithoutAddress()
{
    QFETCH(const QString, option);
    m_host.writeEntry(option, true);

    const bool accepted = showDialog([](QDialog *, QPushButton *acceptButton) {
        acceptButton->click();
    });

    QVERIFY(accepted);
    QCOMPARE(m_host.readEntry(option, true), false);
}

// Before connecting, only a few settings are shown, so the user couldn't see what to correct
void RdpHostSettingsTest::savedInvalidAddress()
{
    const QString address = u"my gateway"_s;
    m_host.writeEntry("useGateway", true);
    m_host.writeEntry("gatewayServer", address);
    m_host.writeEntry("showConfigAgain", true);

    showDialog([&address](const QDialog *dialog, const QPushButton *acceptButton) {
        const QLineEdit *field = findField(dialog, address);
        QVERIFY(field);
        QVERIFY(field->isVisible());
        QVERIFY(!acceptButton->isEnabled());
    });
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
