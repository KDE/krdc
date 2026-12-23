/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "../connectionopener.h"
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

#include <functional>

using namespace Qt::StringLiterals;

// Answers the dialogs that open while it exists, like a user
class DialogAnswerer
{
public:
    explicit DialogAnswerer(const std::function<void(const QWidget *dialog)> &answer)
    {
        QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this, answer]() {
            if (const QWidget *dialog = QApplication::activeModalWidget()) {
                ++count;
                answer(dialog);
            }
        });
        m_timer.start();
    }

    int count = 0;

private:
    QTimer m_timer;
};

static void clickButton(const QWidget *dialog, QDialogButtonBox::StandardButton button)
{
    dialog->findChild<QDialogButtonBox *>()->button(button)->click();
}

class ConnectionOpenerTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void init();
    void openAddress_data();
    void openAddress();
    void renameInHostSettings();
#ifdef HAVE_RDP
    void cancelFile_data();
    void cancelFile();
#endif
#ifdef HAVE_SPICE
    void acceptProxyOfFile_data();
    void acceptProxyOfFile();
#endif

private:
    QUrl writeFile(const QString &name, const QByteArray &content) const;
    Connection openFile(const QString &name, const QByteArray &content) const;

    QTemporaryDir m_dir;
    ProtocolPlugins m_plugins;
    const ConnectionOpener m_opener{&m_plugins, nullptr};
    KConfigGroup m_hosts;
};

void ConnectionOpenerTest::initTestCase()
{
    // Off by default
    KSharedConfig::openConfig()->group(u"Plugins"_s).writeEntry("krdc_testpluginEnabled", true);
    m_plugins.load();
    m_hosts = Settings::self()->config()->group(u"hostpreferences"_s);
}

void ConnectionOpenerTest::init()
{
    m_hosts.deleteGroup();
}

QUrl ConnectionOpenerTest::writeFile(const QString &name, const QByteArray &content) const
{
    QFile file(m_dir.filePath(name));
    if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size()) {
        qFatal("Cannot write %s", qPrintable(file.fileName()));
    }
    return QUrl::fromLocalFile(file.fileName());
}

Connection ConnectionOpenerTest::openFile(const QString &name, const QByteArray &content) const
{
    const std::optional<Connection> connection = m_opener.resolve(writeFile(name, content), {});
    if (!connection) {
        qFatal("Cannot load %s", qPrintable(name));
    }
    return *connection;
}

void ConnectionOpenerTest::openAddress_data()
{
    QTest::addColumn<QUrl>("url");
    QTest::addColumn<bool>("expectedOpen");

    QTest::newRow("trailing slash") << QUrl(u"test://host/"_s) << true;
    QTest::newRow("no host") << QUrl(u"test://"_s) << false;
    QTest::newRow("path") << QUrl(u"test://host/path"_s) << false;
    QTest::newRow("unknown protocol") << QUrl(u"unknown://host"_s) << false;
    QTest::newRow("damaged file") << writeFile(u"damaged.rdp"_s, "damaged") << false;
}

void ConnectionOpenerTest::openAddress()
{
    QFETCH(const QUrl, url);
    QFETCH(const bool, expectedOpen);

    const DialogAnswerer user([](const QWidget *dialog) {
        clickButton(dialog, QDialogButtonBox::Ok);
    });
    std::optional<Connection> connection = m_opener.resolve(url, url.toString());
    const std::unique_ptr<RemoteView> view = connection ? m_opener.createView(*connection, false) : nullptr;

    QCOMPARE(view != nullptr, expectedOpen);
    QCOMPARE(user.count, expectedOpen ? 0 : 1); // told why
}

void ConnectionOpenerTest::renameInHostSettings()
{
    Connection connection;
    connection.url = QUrl(u"test://host"_s);
    connection.name = u"Old name"_s;
    const DialogAnswerer user([](const QWidget *dialog) {
        const auto fields = dialog->findChildren<QLineEdit *>();
        for (QLineEdit *field : fields) {
            if (field->text() == "Old name"_L1) {
                field->setText(u"New name"_s);
            }
        }
        clickButton(dialog, QDialogButtonBox::Ok);
    });

    QVERIFY(m_opener.createView(connection, true));
    QVERIFY(connection.renamed);
    QCOMPARE(connection.name, u"New name"_s);
}

#ifdef HAVE_RDP
void ConnectionOpenerTest::cancelFile_data()
{
    QTest::addColumn<QStringList>("knownHosts");

    QTest::newRow("new host") << QStringList();
    QTest::newRow("known host") << QStringList{u"rdp://host"_s};
}

// The settings of a file are imported before the dialog, for the user to see there
void ConnectionOpenerTest::cancelFile()
{
    QFETCH(const QStringList, knownHosts);
    for (const QString &host : knownHosts) {
        m_hosts.group(host).writeEntry("zoomFactor", 150);
    }

    Connection connection = openFile(u"host.rdp"_s, "full address:s:host\naudiomode:i:2\n");
    const DialogAnswerer user([](const QWidget *dialog) {
        clickButton(dialog, QDialogButtonBox::Cancel);
    });

    QVERIFY(!m_opener.createView(connection, true));
    QCOMPARE(user.count, 1);
    QCOMPARE(m_hosts.groupList(), knownHosts);
}
#endif

#ifdef HAVE_SPICE
void ConnectionOpenerTest::acceptProxyOfFile_data()
{
    QTest::addColumn<bool>("reconnecting");
    QTest::addColumn<int>("expectedQuestions");

    QTest::newRow("first connection") << false << 1;
    QTest::newRow("reconnecting") << true << 0;
}

void ConnectionOpenerTest::acceptProxyOfFile()
{
    QFETCH(const bool, reconnecting);
    QFETCH(const int, expectedQuestions);

    Connection connection = openFile(u"proxied.vv"_s, "[virt-viewer]\ntype=spice\nhost=host\nport=5900\nproxy=http://proxy:3128\n");
    connection.fileAccepted = reconnecting;
    const DialogAnswerer user([](const QWidget *dialog) {
        clickButton(dialog, QDialogButtonBox::Yes);
    });

    QVERIFY(m_opener.createView(connection, false));
    QCOMPARE(user.count, expectedQuestions);
}
#endif

int main(int argc, char *argv[])
{
    QTemporaryDir home;
    for (const char *variable : {"HOME", "XDG_CONFIG_HOME", "XDG_CONFIG_DIRS", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR"}) {
        qputenv(variable, QFile::encodeName(home.path()));
    }
    qputenv("DBUS_SESSION_BUS_ADDRESS", "disabled:");
    qputenv("QT_QPA_PLATFORM", "offscreen");

    QApplication app(argc, argv);

    // Find only this build's plugins, not installed ones
    const QStringList plugins = QStringLiteral(PLUGIN_FILES).split(u',');
    for (const QString &plugin : plugins) {
        if (!QDir().mkpath(home.filePath(u"krdc"_s)) || !QFile::copy(plugin, home.filePath(u"krdc/"_s + QFileInfo(plugin).fileName()))) {
            qFatal("Cannot copy %s", qPrintable(plugin));
        }
    }
    QCoreApplication::setLibraryPaths({home.path()});

    ConnectionOpenerTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "connectionopenertest.moc"
