/*
    SPDX-FileCopyrightText: 2007-2010 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2021 Rafał Lalik <rafallalik@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "hostpreferences.h"
#include "krdc_debug.h"
#include "settings.h"
#include "settingsform.h"

#include <KGuiItem>
#include <KLocalizedString>
#include <KMessageWidget>

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMetaMethod>
#include <QMetaProperty>
#include <QPointer>
#include <QPushButton>
#include <QScrollBar>
#include <QStackedWidget>
#include <QStyle>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>

#ifdef USE_SSH_TUNNEL
#include "sshtunnelwidget.h"

static const char use_ssh_tunnel_config_key[] = "use_ssh_tunnel";
static const char use_ssh_tunnel_loopback_config_key[] = "use_ssh_tunnel_loopback";
static const char ssh_tunnel_port_config_key[] = "ssh_tunnel_port";
static const char ssh_tunnel_user_name_config_key[] = "ssh_tunnel_user_name";
#endif

static const char auto_reconnect_config_key[] = "autoReconnect";

namespace
{
// A row of a form on the settings page that is shown on its own before connecting.
struct QuickRow {
    QFormLayout *form = nullptr;
    int row = -1;
    QFormLayout::ItemRole fieldRole = QFormLayout::FieldRole;
    QWidget *label = nullptr;
    QWidget *field = nullptr;
};

QuickRow quickRowOf(QWidget *field)
{
    QuickRow quickRow;
    const auto forms = field->parentWidget()->findChildren<QFormLayout *>();
    for (QFormLayout *form : forms) {
        form->getWidgetPosition(field, &quickRow.row, &quickRow.fieldRole);
        if (quickRow.row >= 0) {
            quickRow.form = form;
            quickRow.field = field;
            if (QLayoutItem *label = form->itemAt(quickRow.row, QFormLayout::LabelRole)) {
                quickRow.label = label->widget();
            }
            break;
        }
    }
    return quickRow;
}

// Move the same fields between forms so their values survive expanding All Settings.
void showQuickRows(QVBoxLayout *layout, QWidget *page, const QList<QuickRow> &rows, QPushButton *allSettingsButton, QLineEdit *nameField)
{
    auto *quickForm = new QFormLayout;
    for (const QuickRow &row : rows) {
        if (row.label) {
            row.form->removeWidget(row.label);
        }
        row.form->removeWidget(row.field);
        quickForm->addRow(row.label, row.field);
    }
    layout->insertLayout(layout->indexOf(page), quickForm);
    page->hide();
    alignLabelColumns(layout->parentWidget(), page);

    QObject::connect(allSettingsButton, &QPushButton::clicked, page, [layout, page, rows, quickForm, allSettingsButton, nameField]() {
        for (const QuickRow &row : rows) {
            if (row.label) {
                quickForm->removeWidget(row.label);
                row.form->setWidget(row.row, QFormLayout::LabelRole, row.label);
            }
            quickForm->removeWidget(row.field);
            row.form->setWidget(row.row, row.fieldRole, row.field);
        }
        page->show();
        nameField->setFocus(Qt::OtherFocusReason);
        allSettingsButton->hide();
        alignLabelColumns(layout->parentWidget());
    });
}

QString hostDisplayName(const QString &urlString)
{
    const QUrl url(urlString);
    if (url.host().isEmpty()) {
        return urlString;
    }
    // The authority brackets an IPv6 address, so its port stays apart from it.
    return url.adjusted(QUrl::RemoveUserInfo).authority();
}

bool isHiddenOnPage(const QWidget *widget, const QWidget *root)
{
    for (const QWidget *w = widget; w && w != root; w = w->parentWidget()) {
        if (qobject_cast<const QStackedWidget *>(w->parentWidget())) {
            // An inactive tab page is still logically enabled.
            continue;
        }
        if (w->isHidden()) {
            return true;
        }
    }
    return false;
}
}

HostPreferences::HostPreferences(KConfigGroup configGroup, QObject *parent)
    : QObject(parent)
    , m_configGroup(configGroup)
#ifdef USE_SSH_TUNNEL
    , sshTunnelWidget(nullptr)
#endif
    , m_connected(false)
    , m_editConnectionDetails(false)
    , showAgainCheckBox(nullptr)
    , autoReconnectCheckBox(nullptr)
    , connectionNameLineEdit(nullptr)
    , connectionUrlLineEdit(nullptr)
    , reconnectNotice(nullptr)
{
    m_hostConfigured = m_configGroup.hasKey("showConfigAgain");

    // Obsolete, replaced by "zoomFactor"
    if (m_configGroup.hasKey("scaleFactor")) {
        m_configGroup.deleteEntry("scaleFactor");
    }
}

HostPreferences::~HostPreferences()
{
}

KConfigGroup HostPreferences::configGroup()
{
    return m_configGroup;
}

void HostPreferences::acceptConfig()
{
#ifdef USE_SSH_TUNNEL
    if (sshTunnelWidget) {
        setUseSshTunnel(sshTunnelWidget->useSshTunnel());
        setUseSshTunnelLoopback(sshTunnelWidget->useSshTunnelLoopback());
        setSshTunnelPort(sshTunnelWidget->sshTunnelPort());
        setSshTunnelUserName(sshTunnelWidget->sshTunnelUserName());
    }
#endif

    setShowConfigAgain(showAgainCheckBox->isChecked());
    // Unchanged, the host keeps following the global setting.
    if (autoReconnectCheckBox && autoReconnectCheckBox->isChecked() != autoReconnect(m_configGroup)) {
        setAutoReconnect(m_configGroup, autoReconnectCheckBox->isChecked());
    }
}

bool HostPreferences::hostConfigured()
{
    return m_hostConfigured;
}

void HostPreferences::setShowConfigAgain(bool show)
{
    m_configGroup.writeEntry("showConfigAgain", show);
}

bool HostPreferences::showConfigAgain()
{
    return m_configGroup.readEntry("showConfigAgain", true);
}

void HostPreferences::setWalletSupport(bool walletSupport)
{
    m_configGroup.writeEntry("walletSupport", walletSupport);
}

bool HostPreferences::walletSupport()
{
    return m_configGroup.readEntry("walletSupport", true);
}

void HostPreferences::setHeight(int height)
{
    if (height >= 0)
        m_configGroup.writeEntry("height", height);
}

int HostPreferences::height()
{
    return m_configGroup.readEntry("height", Settings::height());
}

void HostPreferences::setWidth(int width)
{
    if (width >= 0)
        m_configGroup.writeEntry("width", width);
}

int HostPreferences::width()
{
    return m_configGroup.readEntry("width", Settings::width());
}

bool HostPreferences::fullscreenScale()
{
    return m_configGroup.readEntry("fullscreenScale", false);
}

void HostPreferences::setFullscreenScale(bool scale)
{
    m_configGroup.writeEntry("fullscreenScale", scale);
}

bool HostPreferences::windowedScale()
{
    return m_configGroup.readEntry("windowedScale", false);
}

void HostPreferences::setWindowedScale(bool scale)
{
    m_configGroup.writeEntry("windowedScale", scale);
}

int HostPreferences::zoomFactor()
{
    return m_configGroup.readEntry("zoomFactor", 100);
}

void HostPreferences::setZoomFactor(int percent)
{
    m_configGroup.writeEntry("zoomFactor", percent);
}

bool HostPreferences::showLocalCursor()
{
    return m_configGroup.readEntry("showLocalCursor", false);
}

void HostPreferences::setShowLocalCursor(bool show)
{
    m_configGroup.writeEntry("showLocalCursor", show);
}

bool HostPreferences::viewOnly()
{
    return m_configGroup.readEntry("viewOnly", false);
}

void HostPreferences::setViewOnly(bool view)
{
    m_configGroup.writeEntry("viewOnly", view);
}

bool HostPreferences::clipboardSharing()
{
    return m_configGroup.readEntry("clipboardSharing", true);
}

void HostPreferences::setClipboardSharing(bool share)
{
    m_configGroup.writeEntry("clipboardSharing", share);
}

bool HostPreferences::autoReconnect(const KConfigGroup &configGroup)
{
    return configGroup.readEntry(auto_reconnect_config_key, Settings::autoReconnect());
}

void HostPreferences::setAutoReconnect(KConfigGroup configGroup, bool reconnect)
{
    configGroup.writeEntry(auto_reconnect_config_key, reconnect);
}

bool HostPreferences::showDialogIfNeeded(QWidget *parent)
{
    if (hostConfigured()) {
        if (showConfigAgain()) {
            qCDebug(KRDC) << "Show config dialog again";
            return execDialog(parent, true);
        } else
            return true; // no changes, no need to save
    } else {
        qCDebug(KRDC) << "No config found, create new";
        if (Settings::showPreferencesForNewConnections())
            return execDialog(parent, true);
        else
            return true;
    }
}

bool HostPreferences::showDialog(QWidget *parent)
{
    return execDialog(parent, false);
}

void HostPreferences::addQuickSetting(QWidget *field)
{
    m_quickSettings.append(field);
}

void HostPreferences::addLiveSetting(QWidget *field, std::function<bool()> isLive)
{
    if (field) {
        m_liveSettings.append({field, std::move(isLive)});
    }
}

void HostPreferences::setupReconnectTracking(QWidget *root)
{
    struct TrackedSetting {
        QWidget *widget = nullptr;
        QMetaProperty property;
        QVariant initialValue;
        std::function<bool()> isLive;
    };

    QList<TrackedSetting> tracked;
    const auto collect = [this, &tracked](auto &self, QWidget *widget, const std::function<bool()> &inheritedIsLive) -> void {
        std::function<bool()> isLive = inheritedIsLive;
        for (const LiveSetting &live : std::as_const(m_liveSettings)) {
            if (live.field == widget) {
                if (!live.isLive) {
                    return;
                }
                isLive = live.isLive;
                break;
            }
        }

        if (qobject_cast<QTabBar *>(widget) || qobject_cast<QScrollBar *>(widget) || qobject_cast<QPushButton *>(widget) || qobject_cast<QToolButton *>(widget)
            || qobject_cast<QDialogButtonBox *>(widget)) {
            return;
        }

        const QMetaProperty prop = widget->metaObject()->userProperty();
        if (prop.isValid() && prop.hasNotifySignal()) {
            tracked.append({widget, prop, prop.read(widget), isLive});
            return;
        }

        for (QObject *child : widget->children()) {
            if (auto *childWidget = qobject_cast<QWidget *>(child)) {
                self(self, childWidget, isLive);
            }
        }
    };
    collect(collect, root, {});

    const QMetaMethod slot = metaObject()->method(metaObject()->indexOfSlot("updateReconnectNotice()"));
    for (const TrackedSetting &entry : std::as_const(tracked)) {
        connect(entry.widget, entry.property.notifySignal(), this, slot);
    }

    m_reconnectCheck = [root, tracked = std::move(tracked)]() {
        for (const TrackedSetting &entry : tracked) {
            if (isHiddenOnPage(entry.widget, root)) {
                continue;
            }
            if (entry.isLive) {
                if (!entry.isLive()) {
                    return true;
                }
            } else if (entry.property.read(entry.widget) != entry.initialValue) {
                return true;
            }
        }
        return false;
    };
}

void HostPreferences::updateReconnectNotice()
{
    if (!reconnectNotice || !m_reconnectCheck) {
        return;
    }

    const bool needsReconnect = m_reconnectCheck();
    if (reconnectNotice->isVisibleTo(reconnectNotice->parentWidget()) == needsReconnect) {
        return;
    }
    reconnectNotice->setVisible(needsReconnect);
    if (needsReconnect) {
        if (QWidget *dialog = reconnectNotice->window()) {
            if (QLayout *layout = dialog->layout()) {
                layout->activate();
            }
            const int neededHeight = dialog->hasHeightForWidth() ? dialog->heightForWidth(dialog->width()) : dialog->sizeHint().height();
            if (dialog->height() < neededHeight) {
                dialog->resize(dialog->width(), neededHeight);
            }
        }
    }
}

bool HostPreferences::execDialog(QWidget *parent, bool beforeConnecting)
{
    const QPointer<QWidget> previousFocus = QApplication::focusWidget();
    auto *dialog = new QDialog(parent);
    if (beforeConnecting) {
        dialog->setWindowTitle(i18nc("@title:window %1 is a host name", "Connect to %1", hostDisplayName(m_configGroup.name())));
    } else {
        dialog->setWindowTitle(i18n("Host Configuration"));
    }
    auto *dialogLayout = new QVBoxLayout(dialog);

    reconnectNotice = nullptr;
    m_reconnectCheck = nullptr;
    if (m_connected) {
        reconnectNotice = new KMessageWidget(i18nc("@info", "Some changes will only take effect after you reconnect to this host."), dialog);
        reconnectNotice->setMessageType(KMessageWidget::Information);
        reconnectNotice->setIcon(QIcon::fromTheme(QStringLiteral("dialog-information")));
        reconnectNotice->setCloseButtonVisible(false);
        reconnectNotice->setWordWrap(true);
        // Keyboard focus belongs to the first setting, not to this note.
        const auto noteChildren = reconnectNotice->findChildren<QWidget *>();
        for (QWidget *child : noteChildren) {
            child->setFocusPolicy(Qt::NoFocus);
        }
        reconnectNotice->hide();
        dialogLayout->addWidget(reconnectNotice);
    }

    auto *body = new QWidget(dialog);
    auto *layout = new QVBoxLayout(body);
    layout->setContentsMargins(0, 0, 0, 0);
    dialogLayout->addWidget(body, 1);

    auto *dialogButtonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
    connect(dialogButtonBox, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    connect(dialogButtonBox, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    QPushButton *acceptButton = dialogButtonBox->button(QDialogButtonBox::Ok);
    acceptButton->setDefault(true);
    if (beforeConnecting) {
        KGuiItem::assign(acceptButton, KGuiItem(i18nc("@action:button", "Co&nnect"), QStringLiteral("network-connect")));
    }

    // Everything but the host options; before connecting, the quick rows stand in for it.
    auto *allSettings = new QWidget(body);
    auto *allSettingsLayout = new QVBoxLayout(allSettings);
    allSettingsLayout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(allSettings);

    connectionNameLineEdit = nullptr;
    connectionUrlLineEdit = nullptr;
    if (m_editConnectionDetails || beforeConnecting) {
        auto *connectionLayout = new QFormLayout;
        connectionNameLineEdit = new QLineEdit(m_connectionName, allSettings);
        connectionLayout->addRow(i18nc("@label:textbox Name of a remote connection", "Na&me:"), connectionNameLineEdit);
        allSettingsLayout->addLayout(connectionLayout);
        allSettingsLayout->addSpacing(allSettings->style()->pixelMetric(QStyle::PM_LayoutVerticalSpacing));

        if (m_editConnectionDetails) {
            connectionUrlLineEdit = new QLineEdit(m_connectionUrl.toDisplayString(QUrl::StripTrailingSlash), allSettings);
            connectionLayout->addRow(i18nc("@label:textbox URL of a remote connection", "&URL:"), connectionUrlLineEdit);

            const auto updateAcceptButton = [acceptButton, this]() {
                const QUrl url = QUrl::fromUserInput(connectionUrlLineEdit->text().trimmed());
                const bool validUrl = url.isValid() && !url.scheme().isEmpty() && (!url.host().isEmpty() || url.port() >= 0)
                    && (url.path().isEmpty() || url.path() == QStringLiteral("/"));
                acceptButton->setEnabled(!connectionNameLineEdit->text().trimmed().isEmpty() && validUrl);
            };
            connect(connectionNameLineEdit, &QLineEdit::textChanged, dialog, updateAcceptButton);
            connect(connectionUrlLineEdit, &QLineEdit::textChanged, dialog, updateAcceptButton);
            updateAcceptButton();
        } else {
            // Without a name, the connection is listed by its address.
            connectionNameLineEdit->setPlaceholderText(m_configGroup.name());
        }
    }

    m_quickSettings.clear();
    m_liveSettings.clear();
    if (connectionNameLineEdit) {
        addLiveSetting(connectionNameLineEdit);
    }

#ifdef USE_SSH_TUNNEL
    sshTunnelWidget = new SshTunnelWidget;
    sshTunnelWidget->setUseSshTunnel(useSshTunnel());
    sshTunnelWidget->setUseSshTunnelLoopback(useSshTunnelLoopback());
    sshTunnelWidget->setSshTunnelPort(sshTunnelPort());
    sshTunnelWidget->setSshTunnelUserName(sshTunnelUserName());
    QWidget *widget = createProtocolSpecificConfigPage(sshTunnelWidget);
    if (!widget) {
        delete sshTunnelWidget;
        sshTunnelWidget = nullptr;
    }
#else
    QWidget *widget = createProtocolSpecificConfigPage(nullptr);
#endif

    if (widget) {
        if (widget->layout())
            widget->layout()->setContentsMargins(0, 0, 0, 0);

        allSettingsLayout->addWidget(widget);
    }

    // Not a quick setting: it matters only after connecting.
    autoReconnectCheckBox = new QCheckBox(i18nc("@option:check", "&Reconnect automatically when the connection is lost"), allSettings);
    autoReconnectCheckBox->setToolTip(i18nc("@info:tooltip",
                                            "When the connection to this host is lost or the remote computer restarts, keep trying to connect again "
                                            "until it is back. Without a change here, this follows the global setting."));
    autoReconnectCheckBox->setChecked(autoReconnect(m_configGroup));
    addLiveSetting(autoReconnectCheckBox);
    auto *autoReconnectLayout = new QFormLayout;
    autoReconnectLayout->addRow(new QWidget(allSettings), autoReconnectCheckBox);
    allSettingsLayout->addSpacing(allSettings->style()->pixelMetric(QStyle::PM_LayoutVerticalSpacing));
    allSettingsLayout->addLayout(autoReconnectLayout);

    if (m_connected) {
        setupReconnectTracking(allSettings);
    }

    showAgainCheckBox = new QCheckBox(body);
    showAgainCheckBox->setText(i18n("Sho&w this dialog again for this host"));
    showAgainCheckBox->setChecked(showConfigAgain());

    // The empty label keeps the options in the field column.
    auto *optionsLayout = new QFormLayout;
    optionsLayout->addRow(new QWidget(body), showAgainCheckBox);
    layout->addSpacing(body->style()->pixelMetric(QStyle::PM_LayoutVerticalSpacing));
    layout->addLayout(optionsLayout);
    layout->addStretch(1);

    QList<QuickRow> quickRows;
    if (beforeConnecting && widget) {
        for (QWidget *field : std::as_const(m_quickSettings)) {
            if (const QuickRow row = quickRowOf(field); row.form) {
                quickRows.append(row);
            }
        }
    }

    auto *buttonLayout = new QHBoxLayout;
    QWidget *lastSetting = showAgainCheckBox;
    if (quickRows.isEmpty()) {
        alignLabelColumns(body);
    } else {
        auto *allSettingsButton = new QPushButton(QIcon::fromTheme(QStringLiteral("configure")), i18nc("@action:button", "&All Settings…"), dialog);
        allSettingsButton->setAutoDefault(false);
        buttonLayout->addWidget(allSettingsButton);
        showQuickRows(layout, allSettings, quickRows, allSettingsButton, connectionNameLineEdit);
        QWidget::setTabOrder(showAgainCheckBox, allSettingsButton);
        lastSetting = allSettingsButton;
    }
    buttonLayout->addStretch(1);
    buttonLayout->addWidget(dialogButtonBox);
    dialogLayout->addSpacing(dialog->style()->pixelMetric(QStyle::PM_LayoutVerticalSpacing));
    dialogLayout->addLayout(buttonLayout);

    // The buttons were created before the fields. Put them after the form in the focus chain.
    QWidget::setTabOrder(lastSetting, acceptButton);
    QWidget::setTabOrder(acceptButton, dialogButtonBox->button(QDialogButtonBox::Cancel));
    for (QWidget *field = body->nextInFocusChain(); field != body; field = field->nextInFocusChain()) {
        if (body->isAncestorOf(field) && field->isVisibleTo(dialog) && field->isEnabled() && (field->focusPolicy() & Qt::TabFocus)) {
            field->setFocus(Qt::OtherFocusReason);
            break;
        }
    }

    const QPointer<QDialog> guard(dialog);
    const bool accepted = dialog->exec() == QDialog::Accepted && guard;
    if (accepted) {
        qCDebug(KRDC) << "HostPreferences config dialog accepted";
        if (connectionNameLineEdit) {
            m_connectionName = connectionNameLineEdit->text().trimmed();
        }
        if (m_editConnectionDetails) {
            m_connectionUrl = QUrl::fromUserInput(connectionUrlLineEdit->text().trimmed());
        }
        acceptConfig();
    }

    reconnectNotice = nullptr;
    m_reconnectCheck = nullptr;
    m_liveSettings.clear();
    delete guard.data();
    if (previousFocus && previousFocus->isVisible() && previousFocus->isEnabled()) {
        previousFocus->setFocus(Qt::OtherFocusReason);
    }
#ifdef USE_SSH_TUNNEL
    sshTunnelWidget = nullptr;
#endif
    showAgainCheckBox = nullptr;
    autoReconnectCheckBox = nullptr;
    connectionNameLineEdit = nullptr;
    connectionUrlLineEdit = nullptr;
    return accepted;
}

void HostPreferences::setShownWhileConnected(bool connected)
{
    m_connected = connected;
}

void HostPreferences::setConnectionDetails(const QString &name, const QUrl &url)
{
    m_editConnectionDetails = true;
    m_connectionName = name;
    m_connectionUrl = url;
}

void HostPreferences::setConnectionName(const QString &name)
{
    m_connectionName = name;
}

QString HostPreferences::connectionName() const
{
    return m_connectionName;
}

QUrl HostPreferences::connectionUrl() const
{
    return m_connectionUrl;
}

#ifdef USE_SSH_TUNNEL
bool HostPreferences::useSshTunnel() const
{
    return m_configGroup.readEntry(use_ssh_tunnel_config_key, false);
}

void HostPreferences::setUseSshTunnel(bool useSshTunnel)
{
    m_configGroup.writeEntry(use_ssh_tunnel_config_key, useSshTunnel);
}

bool HostPreferences::useSshTunnelLoopback() const
{
    return m_configGroup.readEntry(use_ssh_tunnel_loopback_config_key, false);
}

void HostPreferences::setUseSshTunnelLoopback(bool useSshTunnelLoopback)
{
    m_configGroup.writeEntry(use_ssh_tunnel_loopback_config_key, useSshTunnelLoopback);
}

int HostPreferences::sshTunnelPort() const
{
    return m_configGroup.readEntry(ssh_tunnel_port_config_key, 22);
}

void HostPreferences::setSshTunnelPort(int port)
{
    m_configGroup.writeEntry(ssh_tunnel_port_config_key, port);
}

QString HostPreferences::sshTunnelUserName() const
{
    return m_configGroup.readEntry(ssh_tunnel_user_name_config_key, QString());
}

void HostPreferences::setSshTunnelUserName(const QString &userName)
{
    m_configGroup.writeEntry(ssh_tunnel_user_name_config_key, userName);
}
#endif
