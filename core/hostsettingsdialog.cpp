/*
    SPDX-FileCopyrightText: 2007-2010 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2021 Rafał Lalik <rafallalik@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "hostsettingsdialog.h"
#include "hostsettings.h"
#include "krdc_debug.h"
#include "settings.h"
#include "settingsform.h"

#include <KGuiItem>
#include <KLocalizedString>
#include <KMessageWidget>

#include <QAbstractButton>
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
#include <QTabWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

#ifdef USE_SSH_TUNNEL
#include "sshtunnelwidget.h"
#endif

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

void showTabOf(const QWidget *field, const QWidget *root)
{
    const auto tabWidgets = root->findChildren<QTabWidget *>();
    for (QTabWidget *tabs : tabWidgets) {
        for (int i = 0; i < tabs->count(); ++i) {
            if (tabs->widget(i)->isAncestorOf(field)) {
                tabs->setCurrentIndex(i);
            }
        }
    }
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

HostSettingsDialog::HostSettingsDialog(QObject *parent)
    : QObject(parent)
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
}

HostSettingsDialog::~HostSettingsDialog() = default;

void HostSettingsDialog::acceptConfig()
{
#ifdef USE_SSH_TUNNEL
    if (sshTunnelWidget) {
        settings().setUseSshTunnel(sshTunnelWidget->useSshTunnel());
        settings().setUseSshTunnelLoopback(sshTunnelWidget->useSshTunnelLoopback());
        settings().setSshTunnelPort(sshTunnelWidget->sshTunnelPort());
        settings().setSshTunnelUserName(sshTunnelWidget->sshTunnelUserName());
    }
#endif

    settings().setShowConfigAgain(showAgainCheckBox->isChecked());
    // Unchanged, the host keeps following the global setting.
    if (autoReconnectCheckBox && autoReconnectCheckBox->isChecked() != HostSettings::autoReconnect(settings().configGroup())) {
        HostSettings::setAutoReconnect(settings().configGroup(), autoReconnectCheckBox->isChecked());
    }
}

bool HostSettingsDialog::showDialogIfNeeded(QWidget *parent)
{
    const bool show = settings().hostConfigured() ? settings().showConfigAgain() : Settings::showPreferencesForNewConnections();
    return !show || execDialog(parent, true);
}

bool HostSettingsDialog::showDialog(QWidget *parent)
{
    return execDialog(parent, false);
}

void HostSettingsDialog::addQuickSetting(QWidget *field)
{
    m_quickSettings.append(field);
}

void HostSettingsDialog::addLiveSetting(QWidget *field, std::function<bool()> isLive)
{
    if (field) {
        m_liveSettings.append({field, std::move(isLive)});
    }
}

void HostSettingsDialog::addRequiredField(QLineEdit *field, QAbstractButton *option, std::function<bool(const QString &text)> isValid)
{
    m_requiredFields.append({field, option, std::move(isValid)});
}

bool HostSettingsDialog::RequiredField::needsInput() const
{
    const QString text = field->text();
    return option->isChecked() && (text.trimmed().isEmpty() || (isValid && !isValid(text)));
}

bool HostSettingsDialog::canAccept() const
{
    if (std::any_of(m_requiredFields.cbegin(), m_requiredFields.cend(), std::mem_fn(&RequiredField::needsInput))) {
        return false;
    }
    if (!m_editConnectionDetails) {
        return true;
    }
    const QUrl url = QUrl::fromUserInput(connectionUrlLineEdit->text().trimmed());
    const bool validUrl =
        url.isValid() && !url.scheme().isEmpty() && (!url.host().isEmpty() || url.port() >= 0) && (url.path().isEmpty() || url.path() == QStringLiteral("/"));
    return !connectionNameLineEdit->text().trimmed().isEmpty() && validUrl;
}

void HostSettingsDialog::setupReconnectTracking(QWidget *root)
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

void HostSettingsDialog::updateReconnectNotice()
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

bool HostSettingsDialog::execDialog(QWidget *parent, bool beforeConnecting)
{
    const QPointer<QWidget> previousFocus = QApplication::focusWidget();
    auto *dialog = new QDialog(parent);
    if (beforeConnecting) {
        dialog->setWindowTitle(i18nc("@title:window %1 is a host name", "Connect to %1", hostDisplayName(settings().configGroup().name())));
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
        } else {
            // Without a name, the connection is listed by its address.
            connectionNameLineEdit->setPlaceholderText(settings().configGroup().name());
        }
    }

    m_quickSettings.clear();
    m_liveSettings.clear();
    m_requiredFields.clear();
    if (connectionNameLineEdit) {
        addLiveSetting(connectionNameLineEdit);
    }

#ifdef USE_SSH_TUNNEL
    sshTunnelWidget = new SshTunnelWidget;
    sshTunnelWidget->setUseSshTunnel(settings().useSshTunnel());
    sshTunnelWidget->setUseSshTunnelLoopback(settings().useSshTunnelLoopback());
    sshTunnelWidget->setSshTunnelPort(settings().sshTunnelPort());
    sshTunnelWidget->setSshTunnelUserName(settings().sshTunnelUserName());
    QWidget *widget = createProtocolSpecificConfigPage(sshTunnelWidget);
    if (!widget) {
        delete sshTunnelWidget;
        sshTunnelWidget = nullptr;
    }
#else
    QWidget *widget = createProtocolSpecificConfigPage(nullptr);
#endif

    if (widget) {
        if (widget->layout()) {
            widget->layout()->setContentsMargins(0, 0, 0, 0);
        }

        allSettingsLayout->addWidget(widget);
    }

    const auto updateAcceptButton = [acceptButton, this]() {
        acceptButton->setEnabled(canAccept());
    };
    if (m_editConnectionDetails) {
        connect(connectionNameLineEdit, &QLineEdit::textChanged, dialog, updateAcceptButton);
        connect(connectionUrlLineEdit, &QLineEdit::textChanged, dialog, updateAcceptButton);
    }
    for (const RequiredField &required : std::as_const(m_requiredFields)) {
        connect(required.field, &QLineEdit::textChanged, dialog, updateAcceptButton);
        connect(required.option, &QAbstractButton::toggled, dialog, updateAcceptButton);
        connect(required.option, &QAbstractButton::clicked, dialog, [required]() {
            if (required.needsInput()) {
                required.field->setFocus(Qt::OtherFocusReason);
            }
        });
    }
    updateAcceptButton();

    // Not a quick setting: it matters only after connecting.
    autoReconnectCheckBox = new QCheckBox(i18nc("@option:check", "&Reconnect automatically when the connection is lost"), allSettings);
    autoReconnectCheckBox->setToolTip(i18nc("@info:tooltip",
                                            "When the connection to this host is lost or the remote computer restarts, keep trying to connect again "
                                            "until it is back. Without a change here, this follows the global setting."));
    autoReconnectCheckBox->setChecked(HostSettings::autoReconnect(settings().configGroup()));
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
    showAgainCheckBox->setChecked(settings().showConfigAgain());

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
    QPushButton *allSettingsButton = nullptr;
    QWidget *lastSetting = showAgainCheckBox;
    if (quickRows.isEmpty()) {
        alignLabelColumns(body);
    } else {
        allSettingsButton = new QPushButton(QIcon::fromTheme(QStringLiteral("configure")), i18nc("@action:button", "&All Settings…"), dialog);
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
    const auto required = std::find_if(m_requiredFields.cbegin(), m_requiredFields.cend(), std::mem_fn(&RequiredField::needsInput));
    if (required != m_requiredFields.cend()) {
        // Show why the dialog can't be accepted.
        if (allSettingsButton) {
            allSettingsButton->click();
        }
        showTabOf(required->field, allSettings);
        required->field->setFocus(Qt::OtherFocusReason);
    } else {
        for (QWidget *field = body->nextInFocusChain(); field != body; field = field->nextInFocusChain()) {
            if (body->isAncestorOf(field) && field->isVisibleTo(dialog) && field->isEnabled() && (field->focusPolicy() & Qt::TabFocus)) {
                field->setFocus(Qt::OtherFocusReason);
                break;
            }
        }
    }

    const QPointer<QDialog> guard(dialog);
    const bool accepted = dialog->exec() == QDialog::Accepted && guard;
    if (accepted) {
        qCDebug(KRDC) << "Host settings dialog accepted";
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
    m_requiredFields.clear();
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

void HostSettingsDialog::setShownWhileConnected(bool connected)
{
    m_connected = connected;
}

void HostSettingsDialog::setConnectionDetails(const QString &name, const QUrl &url)
{
    m_editConnectionDetails = true;
    m_connectionName = name;
    m_connectionUrl = url;
}

void HostSettingsDialog::setConnectionName(const QString &name)
{
    m_connectionName = name;
}

const QString &HostSettingsDialog::connectionName() const
{
    return m_connectionName;
}

const QUrl &HostSettingsDialog::connectionUrl() const
{
    return m_connectionUrl;
}
