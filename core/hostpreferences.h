/*
    SPDX-FileCopyrightText: 2007 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2021 Rafał Lalik <rafallalik@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef HOSTPREFERENCES_H
#define HOSTPREFERENCES_H

#include "krdccore_export.h"
#include "remoteview.h"

#include <KConfigGroup>

#include <QList>

#include <functional>

class KMessageWidget;
class QCheckBox;
class QLineEdit;
class QWidget;

#ifdef USE_SSH_TUNNEL
class SshTunnelWidget;
#endif

class KRDCCORE_EXPORT HostPreferences : public QObject
{
    Q_OBJECT

public:
    ~HostPreferences() override;

    KConfigGroup configGroup();

    // Default for the remember checkbox; saved credentials can still be used.
    bool walletSupport();
    void setWalletSupport(bool walletSupport);

    /** Whether scaling is enabled when session is full screen. Note: only windowedScale seems to be used. */
    bool fullscreenScale();
    void setFullscreenScale(bool scale);

    /** Whether scaling is enabled when session is not full screen */
    virtual bool windowedScale();
    void setWindowedScale(bool scale);

    /** Zoom in percent when not scaling; 100 is the actual size */
    int zoomFactor();
    void setZoomFactor(int percent);

    bool showLocalCursor();
    void setShowLocalCursor(bool show);

    bool viewOnly();
    void setViewOnly(bool view);

    bool clipboardSharing();
    void setClipboardSharing(bool share);

    /** Whether to reconnect when the connection is lost; follows the global setting until set for the host. */
    static bool autoReconnect(const KConfigGroup &configGroup);
    static void setAutoReconnect(KConfigGroup configGroup, bool reconnect);

    /** Saved height. Generally used for the viewsize. */
    virtual int height();
    void setHeight(int height);
    /** Saved width. Generally used for the viewsize. */
    virtual int width();
    void setWidth(int width);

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
    QString connectionName() const;
    QUrl connectionUrl() const;

#ifdef USE_SSH_TUNNEL
    bool useSshTunnel() const;
    bool useSshTunnelLoopback() const;
    int sshTunnelPort() const;
    QString sshTunnelUserName() const;
#endif

protected:
    HostPreferences(KConfigGroup configGroup, QObject *parent);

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

    /** Called when the user validates the config dialog. */
    virtual void acceptConfig();

    bool hostConfigured();
    bool showConfigAgain();

    KConfigGroup m_configGroup;

private Q_SLOTS:
    void updateReconnectNotice();

private:
    struct LiveSetting {
        QWidget *field = nullptr;
        std::function<bool()> isLive;
    };

    bool execDialog(QWidget *parent, bool beforeConnecting);
    void setupReconnectTracking(QWidget *root);
    void setShowConfigAgain(bool show);

#ifdef USE_SSH_TUNNEL
    void setUseSshTunnel(bool useSshTunnel);
    void setUseSshTunnelLoopback(bool useSshTunnelLoopback);
    void setSshTunnelPort(int port);
    void setSshTunnelUserName(const QString &userName);

    SshTunnelWidget *sshTunnelWidget;
#endif

    bool m_hostConfigured;
    bool m_connected;
    bool m_editConnectionDetails;

    QString m_connectionName;
    QUrl m_connectionUrl;

    QList<QWidget *> m_quickSettings;
    QList<LiveSetting> m_liveSettings;
    std::function<bool()> m_reconnectCheck;

    QCheckBox *showAgainCheckBox;
    QCheckBox *autoReconnectCheckBox;
    QLineEdit *connectionNameLineEdit;
    QLineEdit *connectionUrlLineEdit;
    KMessageWidget *reconnectNotice;
};

#endif
