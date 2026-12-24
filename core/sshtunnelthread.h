/*
    SPDX-FileCopyrightText: 2018 Klarälvdalens Datakonsult AB, a KDAB Group company <info@kdab.com>
    Work sponsored by the LiMux project of the city of Munich

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef SSHTUNNELTHREAD_H
#define SSHTUNNELTHREAD_H

#include <QThread>

#include <QByteArray>
#include <QSemaphore>
#include <QString>

#include <atomic>

#include <libssh/libssh.h>

#include "krdccore_export.h"

class KRDCCORE_EXPORT SshTunnelThread : public QThread
{
    Q_OBJECT
public:
    SshTunnelThread(const QByteArray &host, int port, int tunnelPort, int sshPort, const QByteArray &sshUserName, bool loopback);
    ~SshTunnelThread() override;

    enum PasswordOrigin {
        PasswordFromWallet,
        PasswordFromDialog,
    };

    enum PasswordRequestFlags {
        NoFlags,
        IgnoreWallet,
    };

    enum class Failure {
        Connect, ///< Could not reach the SSH server
        Authentication, ///< The SSH server rejected the credentials
        LocalSocket, ///< Could not open the local end of the tunnel
        HostKey, ///< The SSH server's host key could not be verified or saved
    };
    Q_ENUM(Failure)

    int tunnelPort() const;

    QString password() const;
    void setPassword(const QString &password, PasswordOrigin origin);
    void acceptHostKey();

    void run() override;

Q_SIGNALS:
    // The thread waits for setPassword() or acceptHostKey(); deleting it refuses the request.
    void hostKeyConfirmationRequested(const QString &host, int port, const QString &fingerprint);
    void passwordRequest(PasswordRequestFlags flags);
    void listenReady();
    void errorMessage(const QString &message, SshTunnelThread::Failure failure);

private:
    bool connectToServer(ssh_session session);
    bool verifyHostKey(ssh_session session);

    QByteArray m_host;
    int m_port;
    int m_tunnelPort;
    int m_sshPort;
    QByteArray m_sshUserName;
    bool m_loopback;
    QString m_password;
    PasswordOrigin m_passwordOrigin = PasswordFromWallet;

    QSemaphore m_promptAnswered;
    std::atomic_bool m_stop_thread;
};

#endif
