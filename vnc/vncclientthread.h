/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef VNCCLIENTTHREAD_H
#define VNCCLIENTTHREAD_H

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
#include <variant>

extern "C" {
#include <rfb/rfbclient.h>
}

struct addrinfo;

// Requests from the GUI thread. fire() sends one from the VNC thread and returns false if that failed.

struct ServerDrawsCursorEvent {
    bool serverDraws;

    bool fire(rfbClient *cl) const;
};

struct UpdateQualityEvent {
    VncQualitySettings settings;

    bool fire(rfbClient *cl) const;
};

struct KeyClientEvent {
    int key;
    quint32 keycode; // XT scan code for QEMU extended key events, or 0
    bool pressed;

    bool fire(rfbClient *cl) const;
};

struct PointerClientEvent {
    int x;
    int y;
    int buttonMask;

    bool fire(rfbClient *cl) const;
};

struct ClientCutEvent {
    QString text;

    bool fire(rfbClient *cl) const;
};

struct ResizeDesktopEvent {
    QSize size;

    bool fire(rfbClient *cl) const;
};

using ClientEvent = std::variant<ServerDrawsCursorEvent, UpdateQualityEvent, KeyClientEvent, PointerClientEvent, ClientCutEvent, ResizeDesktopEvent>;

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
    /** Whether the server draws its cursor into the image, instead of sending the shape with gotCursor(). */
    void setServerDrawsCursor(bool serverDraws);
    void resizeDesktop(const QSize &size);

    ColorDepth colorDepth() const;

Q_SIGNALS:
    void imageUpdated();
    void gotCut(const QString &text);
    void gotCursor(const QImage &image, const QPoint &hotspot);
    void cursorMoved(const QPoint &position);
    /** Emitted when the server may never show a cursor. */
    void localCursorNeeded();
    /** @param rejected whether the server rejected the previous password, rather than the connection being lost */
    void passwordRequest(bool includingUsername, bool rejected);
    void outputErrorMessage(VncClientThread::FailureReason reason, const QString &details);

    void clientConnected();
    // The server takes resizeDesktop() requests, though it may still refuse them
    void desktopResizable();

public:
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
    static rfbBool cursorPositionHandlerStatic(rfbClient *cl, int x, int y);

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
    bool m_serverDrawsCursor = false;
    std::mutex m_mutex; // protects m_host, m_port, m_serverDrawsCursor, m_stopSocket, and m_eventQueue
    VncQualitySettings m_qualitySettings;
    ColorDepth m_colorDepth = bpp32;
    std::deque<ClientEvent> m_eventQueue;
    int m_wakePipe[2] = {-1, -1}; // interrupts the wait for server messages when an event is queued
    // color table for 8bit indexed colors
    QList<QRgb> m_colorTable;
    // Set on this thread, delivered from the GUI thread by checkOutputErrorMessage()
    std::mutex m_failureMutex;
    std::optional<FailureReason> m_pendingFailure;
    bool m_failureSet = false; // since the current connection attempt began
    // raw libvncclient or operating system message for the pending failure
    QString m_pendingFailureDetails;
    bool m_passwordError = false;
    bool m_passwordRejected = false; // only used by this thread

    // Initialise the VNC client library object.
    bool clientCreate();
    // Run clientCreate(), again after each wrong password; returns false if it failed or was stopped.
    bool clientCreateWithRetries();
    // Queue an event and wake this thread to send it; m_mutex must be held.
    void queueEvent(ClientEvent event);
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

    void checkOutputErrorMessage();
};

#endif
