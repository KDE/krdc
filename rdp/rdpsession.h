/*
 * SPDX-FileCopyrightText: 2023 Arjen Hiemstra <ahiemstra@heimr.nl>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

#include <QHash>
#include <QImage>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <QSize>

#include <freerdp/channels/rdpei.h>
#include <freerdp/client/cliprdr.h>
#include <freerdp/client/disp.h>
#include <freerdp/client/rdpei.h>
#include <freerdp/freerdp.h>
#include <freerdp/version.h>

#include "remoteconnection.h"

class RdpClipboard;
class RdpDisplay;
class RdpGraphics;
class RdpRemovableDrives;
class RdpSession;
class RdpHostSettings;
class QMimeData;

struct RdpContext {
    rdpClientContext _c;

    RdpSession *session = nullptr;
    RdpClipboard *clipboard = nullptr;
    RdpDisplay *display = nullptr;
};

struct Certificate {
    QString toString() const;

    QString host;
    quint16 port = 0;
    QString commonName;
    QString subject;
    QString issuer;
    QString fingerprint;
    int flags = 0;
};

class RdpSession : public QObject
{
    Q_OBJECT

public:
    struct MonitorGeometry {
        int id = 0;
        QRect virtualRect;
        bool primary = false;
    };

    /**
     * Session state.
     */
    enum class State {
        Initial,
        Starting,
        Connected,
        Running,
        Closed,
    };

    enum class CertificateResult {
        DoNotAccept,
        AcceptTemporarily,
        AcceptPermanently,
    };

    enum class TouchAction {
        Begin,
        Update,
        End,
    };

    using Login = RemoteConnection::Login;

    explicit RdpSession(RemoteConnection *connection);
    ~RdpSession() override;

    /**
     * The current session state.
     */
    State state() const;
    Q_SIGNAL void stateChanged();

    QString host() const;
    void setHost(const QString &newHost);

    QString user() const;
    void setUser(const QString &newUser);

    QString domain() const;
    void setDomain(const QString &newDomain);

    QString password() const;
    void setPassword(const QString &newPassword);

    /** Credential resolved on the GUI thread, before starting the session. */
    void setSavedGatewayPassword(const QString &password)
    {
        m_savedGatewayPassword = password;
    }

    /** Scales KScreen reported, by screen name. The others use their device pixel ratio. */
    void setOutputScaleFactors(const QHash<QString, qreal> &scaleFactors)
    {
        m_outputScaleFactors = scaleFactors;
    }

    /** Ask for the gateway password even if one is saved. */
    void setIgnoreSavedGatewayPassword(bool ignore)
    {
        m_ignoreSavedGatewayPassword = ignore;
    }

    /** Answers onAuthRequested() or onGatewayAuthRequested(). */
    void provideLogin(const Login &login);
    /** Answers onVerifyCertificate() or onVerifyChangedCertificate(). */
    void provideCertificateResult(CertificateResult result);
    /** Answers onGatewayConsentRequested(). To decline, stop the session. */
    void acceptGatewayConsent();

    void setHostSettings(RdpHostSettings *hostSettings);

    QSize size() const;
    void setSize(QSize size);
    Q_SIGNAL void sizeChanged();

    qreal outputScale() const;

    int port() const;
    void setPort(int port);

    bool start();
    void stop();
    /**
     * Stops a session that is still connecting without waiting for it: libraries such as Kerberos
     * can block it for minutes, and cannot be interrupted. Disconnects future signals to the connection;
     * already queued slots must check whether it is quitting. The shared pointer's deleter
     * must use deleteLater(), since the last reference may be released by the background task.
     */
    static void stopInBackground(std::shared_ptr<RdpSession> session);

    /** Sends a key, or a mouse or wheel event whose position is in remote pixels. */
    bool sendEvent(QEvent *event);
    /**
     * Types @p character with a Unicode keyboard event, independent of the keyboard layout.
     * Returns false if the server does not accept Unicode input.
     */
    bool sendUnicodeCharacter(char32_t character);
    /** Whether to send typed characters instead of key positions. Set by start(). */
    bool sendsText() const
    {
        return m_sendsText;
    }
    bool syncKeyState();

    void initializeClipboard(RdpContext *krdp, CliprdrClientContext *cliprdr);
    void initializeDisplay(RdpContext *krdp, DispClientContext *disp);
    void initializeTouch(RdpeiClientContext *rdpei);
    void destroyClipboard();
    void destroyDisplay();
    void destroyTouch();
    bool hasTouchChannel() const;
    bool sendTouchEvent(int externalId, TouchAction action, QPoint position);
    bool sendClipboard(const QMimeData *data);
    /** Whether clipboard data may go in either direction. Set on the GUI thread, read on FreeRDP's threads. */
    void setClipboardExchangeAllowed(bool allowed)
    {
        m_clipboardExchangeAllowed = allowed;
    }
    bool clipboardExchangeAllowed() const
    {
        return m_clipboardExchangeAllowed;
    }
    void remoteClipboardChanged(QMimeData *data);
    bool sendResizeEvent(const QSize newSize);
    void setRemoteCursor(const QCursor &cursor);
    void setRemoteCursorPosition(QPoint position);

    /** The remote desktop. The copy stays valid when the desktop is resized. */
    QImage videoBuffer() const;

    Q_SIGNAL void rectangleUpdated(const QRect &rectangle);

    Q_SIGNAL void errorMessage(unsigned int error);
    // The FreeRDP thread waits for the answer to these until the session is stopped, which refuses the request.
    Q_SIGNAL void onAuthRequested();
    Q_SIGNAL void onGatewayAuthRequested(const QString &user, const QString &domain);
    Q_SIGNAL void onVerifyCertificate(const QString &certificate, bool gateway);
    Q_SIGNAL void onVerifyChangedCertificate(const QString &oldCertificate, const QString &newCertificate, bool gateway);
    Q_SIGNAL void onGatewayConsentRequested(const QString &message);
    Q_SIGNAL void gatewayMessageReceived(const QString &message);
    Q_SIGNAL void onLogonError(const QString &error);

    Q_SIGNAL void cursorChanged(const QCursor cursor);
    Q_SIGNAL void cursorPositionChanged(QPoint position);

    const QList<MonitorGeometry> &monitors() const
    {
        return m_monitors;
    }

    static BOOL preConnect(freerdp *);
    static BOOL postConnect(freerdp *);
    static void postDisconnect(freerdp *);
    static void postFinalDisconnect(freerdp *);

    static BOOL authenticateEx(freerdp *instance, char **username, char **password, char **domain, rdp_auth_reason reason);
    static DWORD verifyCertificateEx(freerdp *, const char *, UINT16 port, const char *, const char *, const char *, const char *, DWORD);
    static DWORD verifyChangedCertificateEx(freerdp *,
                                            const char *,
                                            UINT16,
                                            const char *,
                                            const char *,
                                            const char *,
                                            const char *,
                                            const char *,
                                            const char *,
                                            const char *,
                                            DWORD);
    static BOOL endPaint(rdpContext *);
    static BOOL resizeDisplay(rdpContext *);
    static BOOL playSound(rdpContext *, const PLAY_SOUND_UPDATE *);

    static void channelInitialized(void *context, const ChannelInitializedEventArgs *e);
    static void channelConnected(void *context, const ChannelConnectedEventArgs *e);
    static void channelDisconnected(void *context, const ChannelDisconnectedEventArgs *e);

    static int logonErrorInfo(freerdp *rdp, UINT32 data, UINT32 type);
    static BOOL presentGatewayMessage(freerdp *instance, UINT32 type, BOOL isDisplayMandatory, BOOL isConsentMandatory, size_t length, const WCHAR *message);
    static BOOL chooseSmartcard(freerdp *instance, SmartcardCertInfo **cert_list, DWORD count, DWORD *choice, BOOL gateway);
    static SSIZE_T retryDialog(freerdp *instance, const char *what, size_t current, void *userarg);

    static BOOL clientGlobalInit(void);
    static void clientGlobalUninit(void);

    static BOOL clientContextNew(freerdp *instance, rdpContext *context);
    static void clientContextFree(freerdp *instance, rdpContext *context);

    static int clientContextStart(rdpContext *context);
    static int clientContextStop(rdpContext *context);

    static bool initializeSingleMonitor(rdpSettings *settings, RdpSession *session);
    static bool initializeMultiMonitor(rdpSettings *settings, RdpSession *session);
    bool addDeviceChannels(rdpSettings *settings);

    static RDP_CLIENT_ENTRY_POINTS RdpClientEntry();

private:
    void setState(State newState);
    void setVideoBuffer(QImage &&buffer);

    bool onAuthenticate(char **username, char **password, char **domain);
    bool onAuthenticateGateway(char **username, char **password, char **domain);

    template<typename Answer>
    std::optional<Answer> waitForAnswer(std::optional<Answer> &answer);
    DWORD waitForCertificateResult();
    bool requestGatewayConsent(const QString &message);
    void cancelPrompt();

    void run();

    void emitErrorMessage();

    // Only for the GUI thread: a session that is still stopping outlives its connection.
    QPointer<RemoteConnection> m_connection;

    union {
        // krdc's context
        RdpContext *krdp;
        // freerdp/s context
        rdpContext *rdp;
    } m_context;

    // Shared between the GUI and FreeRDP threads.
    std::mutex m_clipboardMutex;
    std::unique_ptr<RdpClipboard> m_clipboard;
    std::atomic_bool m_clipboardExchangeAllowed = false;
    std::mutex m_displayMutex;
    std::unique_ptr<RdpDisplay> m_display;
    mutable std::mutex m_rdpeiMutex;
    RdpeiClientContext *m_rdpei = nullptr;
    // Handed to the display channel once it connects.
    QSize m_requestedDisplaySize;
    std::unique_ptr<RdpGraphics> m_graphics;
#ifdef HAVE_RDPDR_HOTPLUG
    std::unique_ptr<RdpRemovableDrives> m_removableDrives;
#endif

    std::atomic<State> m_state = State::Initial;

    std::mutex m_promptMutex;
    std::condition_variable m_promptCondition;
    std::optional<Login> m_loginAnswer;
    std::optional<CertificateResult> m_certificateAnswer;
    std::optional<bool> m_consentAnswer;
    bool m_stopping = false;

    // Only the FreeRDP thread uses the login once the session has started.
    QString m_user;
    QString m_domain;
    QString m_password;
    QString m_host;
    int m_port = -1;
    QSize m_size;
    bool m_firstPasswordTry;
    // Not asked about again when FreeRDP connects through the gateway another time.
    std::optional<QString> m_acceptedGatewayMessage;

    bool m_ignoreSavedGatewayPassword = false;
    QString m_savedGatewayPassword;
    bool m_needKeyStateSync = true;
    bool m_sendsText = false;
    bool m_useDefaultKerberosRealm = false;

    std::thread m_thread;

    mutable std::mutex m_videoBufferMutex; // also protects m_size, once connected
    QImage m_videoBuffer;
    std::atomic_bool m_errorEmitted = false;

    // Owned by the connection, so only for the GUI thread too.
    RdpHostSettings *m_hostSettings = nullptr;
    QList<MonitorGeometry> m_monitors;
    QHash<QString, qreal> m_outputScaleFactors;
};
