/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef VNCCLIENTTHREAD_H
#define VNCCLIENTTHREAD_H

#include "remoteview.h"
#include "vncquality.h"

#include <QImage>
#include <QPoint>
#include <QRegion>
#include <QThread>

#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

extern "C" {
#include <rfb/rfbclient.h>
}

struct addrinfo;

class ClientEvent
{
public:
    virtual ~ClientEvent();

    virtual bool fire(rfbClient *) = 0;
    virtual bool flushOnStop() const
    {
        return false;
    }
};

class ShowLocalCursorEvent : public ClientEvent
{
public:
    explicit ShowLocalCursorEvent(bool show)
        : m_show(show)
    {
    }

    bool fire(rfbClient *) override;

private:
    bool m_show;
};

class UpdateQualityEvent : public ClientEvent
{
public:
    explicit UpdateQualityEvent(const VncQualitySettings &settings)
        : m_settings(settings)
    {
    }

    bool fire(rfbClient *) override;

private:
    VncQualitySettings m_settings;
};

class KeyClientEvent : public ClientEvent
{
public:
    KeyClientEvent(int key, quint32 keycode, int pressed)
        : m_key(key)
        , m_keycode(keycode)
        , m_pressed(pressed)
    {
    }

    bool fire(rfbClient *) override;
    bool flushOnStop() const override
    {
        return !m_pressed;
    }

private:
    int m_key;
    quint32 m_keycode; // XT scan code for QEMU extended key events, or 0
    int m_pressed;
};

class PointerClientEvent : public ClientEvent
{
public:
    PointerClientEvent(int x, int y, int buttonMask)
        : m_x(x)
        , m_y(y)
        , m_buttonMask(buttonMask)
    {
    }

    bool fire(rfbClient *) override;

private:
    int m_x;
    int m_y;
    int m_buttonMask;
};

class ClientCutEvent : public ClientEvent
{
public:
    explicit ClientCutEvent(const QString &text)
        : text(text)
    {
    }

    bool fire(rfbClient *) override;

private:
    QString text;
};

class VncClientThread : public QThread
{
    Q_OBJECT

public:
    enum ColorDepth {
        bpp32,
        bpp16,
        bpp8,
    };
    Q_ENUM(ColorDepth)

    // Why the connection failed
    enum class FailureReason {
        ServerNotFound,
        ConnectionRefused,
        NoResponse,
        NetworkUnreachable,
        CouldNotConnect,
        AuthenticationFailed,
        TooManyAuthenticationTries,
        UnsupportedAuthenticationType,
        ServerClosedConnection,
        ConnectionInterrupted,
        AppleCompatibility, // not an error: the server needs a local cursor
    };
    Q_ENUM(FailureReason)

    struct FrameUpdate {
        QRegion dirtyRegion;
        QSize size;
    };

    explicit VncClientThread(QObject *parent = nullptr);
    ~VncClientThread() override;
    FrameUpdate takePendingUpdate();
    template<typename Fn>
    void withImage(Fn &&fn)
    {
        std::scoped_lock locker(m_imageMutex);
        fn(std::as_const(m_image));
    }
    void stop();
    void shutdownWrite();
    void setHost(const QString &host);
    void setPort(int port);
    void setQualitySettings(VncColorDepth colorDepth, const VncQualitySettings &settings);
    void updateQualitySettings(const VncQualitySettings &settings);
    void provideCredentials(const QString &password, const QString &username = QString());
    void cancelCredentials();
    void setShowLocalCursor(bool show);

    ColorDepth colorDepth() const;

Q_SIGNALS:
    void imageUpdated();
    void gotCut(const QString &text);
    void gotCursor(const QImage &image, const QPoint &hotspot);
    void passwordRequest(bool includingUsername = false);
    void outputErrorMessage(VncClientThread::FailureReason reason, const QString &details);

    void clientConnected();

public Q_SLOTS:
    void mouseEvent(int x, int y, int buttonMask);
    void keyEvent(int key, quint32 keycode, bool pressed);
    void clientCut(const QString &text);

protected:
    void run() override;

private:
    void setClientColorDepth(rfbClient *cl, ColorDepth cd);
    void setColorDepth(ColorDepth colorDepth);

    // These static methods are callback functions for libvncclient. Each
    // of them calls back into the corresponding member function via some
    // TLS-based logic.
    static rfbBool newclientStatic(rfbClient *cl);
    static void updatefbStaticPartial(rfbClient *cl, int x, int y, int w, int h);
    static void updateFbStaticFinished(rfbClient *cl);
    static void cuttextStatic(rfbClient *cl, const char *text, int textlen);
    static void cuttextUtf8Static(rfbClient *cl, const char *text, int textlen);
    static char *passwdHandlerStatic(rfbClient *cl);
    static rfbCredential *credentialHandlerStatic(rfbClient *cl, int credentialType);
    static void outputHandlerStatic(const char *format, ...);
    static void cursorShapeHandlerStatic(rfbClient *cl, int xhot, int yhot, int width, int height, int bpp);

    // Member functions corresponding to the above static methods.
    rfbBool newclient();
    void updatefbPartial(int x, int y, int w, int h);
    void updatefbFinished();
    void cuttext(const char *text, int textlen, bool utf8);
    char *passwdHandler();
    rfbCredential *credentialHandler(int credentialType);
    void outputHandler(const char *format, va_list args);

    bool waitForCredentials(bool includingUsername, QString &password, QString &username);

    enum class CredentialState {
        Idle,
        Waiting,
        Provided,
        Canceled,
    };

    std::unique_ptr<uint8_t[]> m_frameBuffer; // private to libvncclient on this thread
    std::mutex m_imageMutex;
    QImage m_image; // owning copy shared with the GUI under m_imageMutex
    QRegion m_dirtyRegion; // accumulated damage for the GUI under m_imageMutex
    bool m_updatePending = false;
    QRegion m_frameDirtyRegion; // worker-only damage for the in-progress RFB update
    bool m_frameReallocated = false;
    rfbClient *cl;
    struct DnsLookup;
    std::shared_ptr<DnsLookup> m_dnsLookup; // active getaddrinfo() worker state, guarded by m_mutex
    int m_stopSocket = -1; // duplicate of cl->sock for stop(), as libvncclient may close its own at any time
    QString m_host;
    std::mutex m_credentialMutex;
    std::condition_variable m_credentialCondition;
    CredentialState m_credentialState = CredentialState::Idle;
    QString m_password;
    QString m_username;
    bool m_credentialsCanceled = false;
    int m_port = 0;
    bool m_showLocalCursor = false;
    std::mutex m_mutex; // protects m_host, m_port, m_showLocalCursor, m_stopSocket, and m_eventQueue
    VncQualitySettings m_qualitySettings;
    ColorDepth m_colorDepth = bpp32;
    std::deque<std::unique_ptr<ClientEvent>> m_eventQueue;
    // color table for 8bit indexed colors
    QVector<QRgb> m_colorTable;
    // Set on this thread, delivered from the GUI thread by checkOutputErrorMessage()
    std::mutex m_failureMutex;
    std::optional<FailureReason> m_pendingFailure;
    bool m_failureSet = false; // since the current connection attempt began
    // raw libvncclient or operating system message for the pending failure
    QString m_pendingFailureDetails;
    bool m_passwordError = false;

    // Initialise the VNC client library object.
    bool clientCreate();
    // Run clientCreate(), again after each wrong password; returns false if it failed or was stopped.
    bool clientCreateWithRetries();
    // Send the events queued by the GUI thread; returns false if one could not be sent.
    bool sendQueuedEvents();
    // Flush queued key releases before closing a healthy connection, without blocking if the socket cannot write.
    void flushKeyReleases();

    // Open the TCP connection to the server; returns the socket, or -1 after reporting why it failed.
    int connectToServer(int timeoutSeconds);
    // Resolve the server's addresses; returns nullptr if stopped, or after reporting why it failed.
    addrinfo *lookUpHost(const QString &hostName, int portNumber);
    // Wait for a non-blocking connect(); returns 0 or the errno it failed with.
    int waitForConnected(int sock, int timeoutSeconds);
    void setPendingFailure(FailureReason reason, const QString &details);

    // Uninitialise the VNC client library object.
    void clientDestroy();
    void closeStopSocket();

    // Turn on keepalive support.
    void clientSetKeepalive();

private Q_SLOTS:
    void checkOutputErrorMessage();
};

#endif
