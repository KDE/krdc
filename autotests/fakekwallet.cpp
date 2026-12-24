/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "fakekwallet.h"

#include <QDBusConnectionInterface>

static constexpr QLatin1String ServiceName("org.kde.kwalletd6");

FakeKWallet::FakeKWallet()
    : m_bus(QDBusConnection::sessionBus())
{
    const QDBusConnectionInterface *bus = m_bus.interface();
    if (!bus || bus->activatableServiceNames().value() != QStringList{QStringLiteral("org.freedesktop.DBus")}) {
        qFatal("This is not the test's private session bus");
    }
    if (!m_bus.registerObject(QStringLiteral("/modules/kwalletd6"), this, QDBusConnection::ExportScriptableSlots) || !m_bus.registerService(ServiceName)) {
        qFatal("Cannot register the fake KWallet");
    }
}

FakeKWallet::~FakeKWallet()
{
    m_bus.unregisterService(ServiceName);
}

QString FakeKWallet::networkWallet()
{
    return QStringLiteral("fake");
}

int FakeKWallet::open(const QString &, qlonglong, const QString &)
{
    return 1;
}

int FakeKWallet::entryType(int, const QString &, const QString &key, const QString &)
{
    // KWallet::Wallet::EntryType
    static constexpr int Unknown = 0;
    static constexpr int Password = 1;
    return passwords.contains(key) ? Password : Unknown;
}

QString FakeKWallet::readPassword(int, const QString &, const QString &key, const QString &)
{
    if (onRead) {
        onRead();
    }
    return passwords.value(key);
}

int FakeKWallet::writePassword(int, const QString &, const QString &key, const QString &value, const QString &)
{
    passwords.insert(key, value);
    savedPasswords << value;
    return 0;
}

int FakeKWallet::removeEntry(int, const QString &, const QString &key, const QString &)
{
    return passwords.remove(key) > 0 ? 0 : -3;
}
