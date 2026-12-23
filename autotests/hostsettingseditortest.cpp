/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "../hostsettingseditor.h"
#include "../bookmarkstore.h"
#include "../protocolplugins.h"
#include "settings.h"

#include <QApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QLineEdit>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

using namespace Qt::StringLiterals;

static constexpr auto OldName = "Old name"_L1;
static constexpr auto NewName = "New name"_L1;
static constexpr auto OldAddress = "test://old"_L1;

class HostSettingsEditorTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void editBookmark_data();
    void editBookmark();

private:
    ProtocolPlugins m_plugins;
};

void HostSettingsEditorTest::initTestCase()
{
    // Off by default
    KSharedConfig::openConfig()->group(u"Plugins"_s).writeEntry("krdc_testpluginEnabled", true);
    m_plugins.load();
    QVERIFY(m_plugins.find(QUrl(OldAddress)));
}

void HostSettingsEditorTest::editBookmark_data()
{
    QTest::addColumn<QString>("address");
    QTest::addColumn<QString>("expectedName");
    QTest::addColumn<QString>("expectedAddress");

    QTest::addRow("rename") << u"test://old"_s << u"New name"_s << u"test://old"_s;
    QTest::addRow("move") << u"test://new"_s << u"New name"_s << u"test://new"_s;
    QTest::addRow("address of another protocol") << u"other://new"_s << u"Old name"_s << u"test://old"_s;
}

void HostSettingsEditorTest::editBookmark()
{
    QFETCH(const QString, address);
    QFETCH(const QString, expectedName);
    QFETCH(const QString, expectedAddress);

    const QTemporaryDir dir;
    BookmarkStore bookmarks(dir.filePath(u"bookmarks.xml"_s));
    bookmarks.add(QUrl(OldAddress), OldName);
    KConfigGroup hosts = Settings::self()->config()->group(u"hostpreferences"_s);
    hosts.deleteGroup();
    hosts.group(OldAddress).writeEntry("zoomFactor", 150);

    // Fills in and accepts the settings dialog, and closes the error message that can follow it
    QTimer user;
    connect(&user, &QTimer::timeout, this, [address]() {
        const QWidget *dialog = QApplication::activeModalWidget();
        if (!dialog) {
            return;
        }
        const auto fields = dialog->findChildren<QLineEdit *>();
        for (QLineEdit *field : fields) {
            if (field->text() == OldName) {
                field->setText(NewName);
            } else if (field->text() == OldAddress) {
                field->setText(address);
            }
        }
        dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
    });
    user.start();

    HostSettingsEditor(&m_plugins, &bookmarks).editConnection(OldAddress, false, nullptr);

    QCOMPARE(bookmarks.find(expectedAddress).fullText(), expectedName);
    QCOMPARE(hosts.groupList(), QStringList{expectedAddress});
    QCOMPARE(hosts.group(expectedAddress).readEntry("zoomFactor", 0), 150);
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

    // Find only this build's plugin, not installed ones
    const QFileInfo plugin(QStringLiteral(TEST_PLUGIN_FILE));
    if (!QDir(home.path()).mkdir(u"krdc"_s) || !QFile::copy(plugin.filePath(), home.filePath(u"krdc/"_s + plugin.fileName()))) {
        qFatal("Cannot copy the test plugin");
    }
    QCoreApplication::setLibraryPaths({home.path()});

    HostSettingsEditorTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "hostsettingseditortest.moc"
