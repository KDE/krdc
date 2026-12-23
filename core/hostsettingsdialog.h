/*
    SPDX-FileCopyrightText: 2007 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2021 Rafał Lalik <rafallalik@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef HOSTSETTINGSDIALOG_H
#define HOSTSETTINGSDIALOG_H

#include "krdccore_export.h"
#include "remoteconnection.h"

#include <QList>

#include <functional>

class HostSettings;
class KMessageWidget;
class QAbstractButton;
class QCheckBox;
class QLineEdit;
class QWidget;

#ifdef USE_SSH_TUNNEL
class SshTunnelWidget;
#endif

/** Shows the settings of one host in a dialog, and saves them when it is accepted. */
class KRDCCORE_EXPORT HostSettingsDialog : public QObject
{
    Q_OBJECT

public:
    ~HostSettingsDialog() override;

    /**
     * Show the configuration dialog if needed, ie. if the user did
     * check "show this dialog again for this host".
     * Returns true if user pressed ok.
     */
    bool showDialogIfNeeded(QWidget *parent);

    /** Show the configuration dialog */
    bool showDialog(QWidget *parent);

    /** If @p connected is true, a message is shown that settings might only apply after a reconnect. */
    void setShownWhileConnected(bool connected);

    /** Show editable connection identity fields in the configuration dialog. */
    void setConnectionDetails(const QString &name, const QUrl &url);
    /** The name of the connection, which all settings before connecting let the user change. */
    void setConnectionName(const QString &name);
    const QString &connectionName() const;
    const QUrl &connectionUrl() const;

protected:
    explicit HostSettingsDialog(QObject *parent);

    /** The settings that the dialog shows and saves. */
    virtual HostSettings &settings() = 0;

    virtual QWidget *createProtocolSpecificConfigPage(QWidget *sshTunnelWidget) = 0;

    /**
     * Show @p field, with its label, in the short dialog shown before connecting. Use it for the
     * one or two settings that most often need a change for this protocol, the display first.
     * @p field must be a field of a QFormLayout on the protocol specific page.
     * Call this from createProtocolSpecificConfigPage().
     */
    void addQuickSetting(QWidget *field);

    /**
     * Mark @p field (and any input widgets inside it) as applying immediately to an open
     * session without reconnecting. Settings that are not marked live show a reconnect notice
     * when changed while connected.
     *
     * Optional @p isLive may return false when @p field's current state still requires
     * reconnecting (for example, a preset that also changes a non-live setting).
     * Call this from createProtocolSpecificConfigPage().
     */
    void addLiveSetting(QWidget *field, std::function<bool()> isLive = {});

    /**
     * The dialog can only be accepted if @p field is filled in or @p option is unchecked.
     *
     * Optional @p isValid may return false for a text that can't be used.
     * Call this from createProtocolSpecificConfigPage().
     */
    void addRequiredField(QLineEdit *field, QAbstractButton *option, std::function<bool(const QString &text)> isValid = {});

    /** Called when the user validates the config dialog. */
    virtual void acceptConfig();

private Q_SLOTS:
    void updateReconnectNotice();

private:
    struct LiveSetting {
        QWidget *field = nullptr;
        std::function<bool()> isLive;
    };

    struct RequiredField {
        QLineEdit *field = nullptr;
        QAbstractButton *option = nullptr;
        std::function<bool(const QString &text)> isValid;

        bool needsInput() const;
    };

    bool execDialog(QWidget *parent, bool beforeConnecting);
    bool canAccept() const;
    void setupReconnectTracking(QWidget *root);

#ifdef USE_SSH_TUNNEL
    SshTunnelWidget *sshTunnelWidget;
#endif

    bool m_connected;
    bool m_editConnectionDetails;

    QString m_connectionName;
    QUrl m_connectionUrl;

    QList<QWidget *> m_quickSettings;
    QList<LiveSetting> m_liveSettings;
    QList<RequiredField> m_requiredFields;
    std::function<bool()> m_reconnectCheck;

    QCheckBox *showAgainCheckBox;
    QCheckBox *autoReconnectCheckBox;
    QLineEdit *connectionNameLineEdit;
    QLineEdit *connectionUrlLineEdit;
    KMessageWidget *reconnectNotice;
};

#endif
