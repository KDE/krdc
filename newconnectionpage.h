/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2009-2010 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef NEWCONNECTIONPAGE_H
#define NEWCONNECTIONPAGE_H

#include <QUrl>
#include <QWidget>

class BookmarkStore;
class ConnectionListView;
class RemoteDesktopsModel;

class KComboBox;
class KLineEdit;

/** The New Connection tab: an address to connect to, which also filters the list of known connections. */
class NewConnectionPage : public QWidget
{
    Q_OBJECT
public:
    NewConnectionPage(RemoteDesktopsModel *model, BookmarkStore *store, QWidget *parent = nullptr);

    /** Sets the protocols to choose from. Keeps the current one, or selects the default if it is gone. */
    void setProtocols(const QStringList &schemes);
    void setProtocol(const QString &scheme);

    /** The entered address with its protocol. Can be invalid. */
    QUrl address() const;
    /** The address as the user typed it. */
    QString addressText() const;
    void setAddress(const QUrl &url);
    void clearAddress();

    void focusAddress(Qt::FocusReason reason);
    /** Focuses the address and selects it, so that typing replaces it. */
    void selectAddress();

Q_SIGNALS:
    /** The user wants to connect to address(). */
    void addressEntered();
    /** The user wants to connect to an entry of the list. */
    void connectRequested(const QString &url, const QString &name);
    void settingsRequested(const QString &url);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    KComboBox *m_protocolInput;
    KLineEdit *m_addressInput;
    ConnectionListView *m_list;
};

#endif
