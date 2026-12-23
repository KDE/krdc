/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2009-2010 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "newconnectionpage.h"
#include "connectionlistview.h"
#include "krdc_debug.h"
#include "remotedesktopsmodel.h"
#include "settings.h"

#include <KComboBox>
#include <KLineEdit>
#include <KLocalizedString>

#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QVBoxLayout>

static QString withoutScheme(const QUrl &url, QUrl::FormattingOptions options = QUrl::None)
{
    static const QRegularExpression leadingSlashes(QStringLiteral("^/+"));
    return url.toString(options | QUrl::RemoveScheme).remove(leadingSlashes);
}

// Decodes existing %XX escapes first. Saved settings depend on this encoding, see HostSettingsEditor::configGroup().
static QString percentEncoded(const QString &loginPart)
{
    QUrl url;
    url.setUserName(loginPart, QUrl::TolerantMode);
    return QString::fromLatin1(QUrl::toPercentEncoding(url.userName(QUrl::FullyDecoded)));
}

NewConnectionPage::NewConnectionPage(RemoteDesktopsModel *model, BookmarkStore *store, QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(QMargins(8, 4, 8, 4));

    auto *addressLabel = new QLabel(i18nc("@label:textbox", "Connect &to:"), this);
    m_protocolInput = new KComboBox(this);
    m_protocolInput->setAccessibleName(i18nc("@label:listbox", "Protocol"));
    m_addressInput = new KLineEdit(this);
    addressLabel->setBuddy(m_addressInput);
    m_addressInput->setClearButtonEnabled(true);
    m_addressInput->setPlaceholderText(i18n("Type here to connect to an address and filter the list."));
    m_addressInput->setToolTip(i18n("Type an IP or DNS Name here. Clear the line to get a list of connection methods."));
    connect(m_addressInput, &QLineEdit::returnPressed, this, &NewConnectionPage::addressEntered);

    auto *connectButton = new QPushButton(QIcon::fromTheme(QStringLiteral("network-connect")), i18nc("@action:button", "Co&nnect"), this);
    connectButton->setToolTip(i18nc("@info:tooltip", "Connect to the address"));
    connect(connectButton, &QPushButton::clicked, this, &NewConnectionPage::addressEntered);

    auto *connectLayout = new QHBoxLayout;
    connectLayout->addWidget(addressLabel);
    connectLayout->addWidget(m_protocolInput);
    connectLayout->addWidget(m_addressInput, 1);
    connectLayout->addWidget(connectButton);
    connectLayout->setContentsMargins(QMargins(0, 6, 0, 10));
    layout->addLayout(connectLayout);

    m_list = new ConnectionListView(model, store, ConnectionListView::Style::Details, this);
    m_list->installEventFilter(this);
    m_addressInput->installEventFilter(this);
    connect(m_addressInput, &QLineEdit::textChanged, m_list, &ConnectionListView::setFilter);
    connect(m_list, &ConnectionListView::connectRequested, this, &NewConnectionPage::connectRequested);
    connect(m_list, &ConnectionListView::settingsRequested, this, &NewConnectionPage::settingsRequested);
    connect(m_list, &QAbstractItemView::clicked, this, [this](const QModelIndex &index) {
        const QString urlString = index.data(RemoteDesktopsModel::UrlRole).toString();
        if (!urlString.isEmpty()) {
            const QUrl url(urlString);
            const QSignalBlocker blocker(m_addressInput); // so we don't filter the address list on click
            m_addressInput->setText(withoutScheme(url));
            setProtocol(url.scheme());
        }
    });
    layout->addWidget(m_list);
}

void NewConnectionPage::setProtocols(const QStringList &schemes)
{
    const QString current = m_protocolInput->currentText();
    m_protocolInput->clear();
    m_protocolInput->addItems(schemes);
    setProtocol(schemes.contains(current) ? current : Settings::defaultProtocol());
}

void NewConnectionPage::setProtocol(const QString &scheme)
{
    m_protocolInput->setCurrentText(scheme);
}

QUrl NewConnectionPage::address() const
{
    QString userInput = m_addressInput->text().trimmed();

    // An address with a scheme, such as a pasted one, picks its protocol
    QString scheme = m_protocolInput->currentText();
    static const QRegularExpression schemeExpression(QStringLiteral("^([a-zA-Z][a-zA-Z0-9+.-]*)://"));
    if (const QRegularExpressionMatch match = schemeExpression.match(userInput); match.hasMatch()) {
        const int index = m_protocolInput->findText(match.captured(1).toLower());
        if (index < 0) {
            return QUrl();
        }
        scheme = m_protocolInput->itemText(index);
        userInput = userInput.mid(match.capturedLength());
    }
    // percent encode the user name and password so QUrl can parse them
    static const QRegularExpression hostExpression(QStringLiteral("@[^@]+$"));
    const int lastAtIndex = userInput.indexOf(hostExpression);
    if (lastAtIndex > 0) {
        const QString login = userInput.left(lastAtIndex);
        const auto colonIndex = login.indexOf(u':');
        QString encodedLogin = percentEncoded(login.left(colonIndex)); // all of it without a colon
        if (colonIndex >= 0) {
            encodedLogin += u':' + percentEncoded(login.mid(colonIndex + 1));
        }
        userInput = encodedLogin + userInput.mid(lastAtIndex);
    }

    QUrl url(scheme + QStringLiteral("://") + userInput);
    qCDebug(KRDC) << "input url" << url.toDisplayString(); // without the password
    return url;
}

QString NewConnectionPage::addressText() const
{
    return m_addressInput->text();
}

void NewConnectionPage::setAddress(const QUrl &url)
{
    setProtocol(url.scheme());
    m_addressInput->setText(withoutScheme(url, QUrl::RemovePassword));
}

void NewConnectionPage::clearAddress()
{
    m_addressInput->clear();
}

void NewConnectionPage::focusAddress(Qt::FocusReason reason)
{
    m_addressInput->setFocus(reason);
}

void NewConnectionPage::selectAddress()
{
    m_addressInput->setFocus();
    m_addressInput->selectAll();
}

bool NewConnectionPage::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::KeyPress) {
        const auto *keyEvent = static_cast<QKeyEvent *>(event);
        const QAbstractItemModel *model = m_list->model();
        if (watched == m_addressInput && keyEvent->key() == Qt::Key_Down && keyEvent->modifiers() == Qt::NoModifier && model->rowCount() > 0) {
            m_list->setFocus(Qt::TabFocusReason);
            const QModelIndex current = m_list->currentIndex();
            m_list->setCurrentIndex(current.isValid() ? current : model->index(0, RemoteDesktopsModel::Title));
            return true;
        }
        if (watched == m_list && keyEvent->key() == Qt::Key_Up && keyEvent->modifiers() == Qt::NoModifier && m_list->currentIndex().row() <= 0) {
            m_addressInput->setFocus(Qt::BacktabFocusReason);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}
