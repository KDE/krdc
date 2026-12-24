/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef FAKEKWALLET_H
#define FAKEKWALLET_H

#include <QDBusConnection>
#include <QMap>
#include <QObject>
#include <QStringList>

#include <functional>

/**
 * The parts of KWallet's D-Bus interface that QtKeychain uses, with a wallet in memory.
 *
 * It aborts the test unless the session bus is one that can't start services (privatebus.conf), so
 * that nothing can reach the user's wallet.
 */
class FakeKWallet : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.KWallet")

public:
    FakeKWallet();
    ~FakeKWallet() override;

    QMap<QString, QString> passwords;
    /** Every password saved so far, in order. */
    QStringList savedPasswords;
    /** Called before a password is read. */
    std::function<void()> onRead;

public Q_SLOTS:
    Q_SCRIPTABLE QString networkWallet();
    Q_SCRIPTABLE int open(const QString &wallet, qlonglong window, const QString &application);
    Q_SCRIPTABLE int entryType(int handle, const QString &folder, const QString &key, const QString &application);
    Q_SCRIPTABLE QString readPassword(int handle, const QString &folder, const QString &key, const QString &application);
    Q_SCRIPTABLE int writePassword(int handle, const QString &folder, const QString &key, const QString &value, const QString &application);
    Q_SCRIPTABLE int removeEntry(int handle, const QString &folder, const QString &key, const QString &application);

private:
    QDBusConnection m_bus;
};

#endif
