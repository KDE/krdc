/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef FAKEVNCSERVER_H
#define FAKEVNCSERVER_H

#include <QByteArray>
#include <QList>
#include <QPoint>
#include <QStringList>
#include <QTcpServer>

#include <rfb/rfb.h>

#include <vector>

class QSocketNotifier;

/**
 * A VNC server on a free loopback port that records input, clipboard, pixel format and encoding
 * settings from one client at a time. It runs in the event loop of the thread that creates it.
 */
class FakeVncServer : public QTcpServer
{
public:
    struct Options {
        QByteArray desktopName = QByteArrayLiteral("FakeVNC");
        bool qemuExtendedKeys = false;
        /** Asks for a password (at most 8 characters) unless empty. */
        QByteArray password;
    };

    struct PointerEvent {
        int buttonMask = 0;
        int x = 0;
        int y = 0;

        bool operator==(const PointerEvent &) const = default;
    };

    struct EncodingState {
        int bitsPerPixel = 0;
        int preferredEncoding = -1;
        int compressLevel = -1;
        int jpegQualityLevel = -1;
        bool cursorShapes = false;
    };

    FakeVncServer();
    explicit FakeVncServer(const Options &options);
    ~FakeVncServer() override;

    void sendServerCutText(const QString &text);
    /** Moves the cursor as a user at the server does. */
    void moveCursor(const QPoint &position);
    /** Resets the connection, so that the client can't send anything more. */
    void resetConnection();
    bool hasClient() const;
    int connectionCount() const;
    int setEncodingsCount() const;
    EncodingState encodingState() const;

    enum class LoginAnswer {
        CheckPassword,
        Reject,
        Disconnect,
        TooManyTries,
    };
    LoginAnswer loginAnswer = LoginAnswer::CheckPassword;

    /** Keys received in order: "sym <hex> down/up" or "ext <sym-hex> <xt-hex> down/up". */
    QStringList keyboardEvents;
    QList<PointerEvent> pointerEvents;
    QStringList cutTexts;
    /** Requested desktop sizes with their screens: "<desktop>: <id>+<x>+<y> <size>". The height is granted in steps of 8. */
    QStringList desktopSizeRequests;

protected:
    void incomingConnection(qintptr socket) override;

private:
    void closeClient();
    void processReadable();
    void sendQemuExtendedKeyAck();

    static rfbBool checkPassword(rfbClientPtr cl, const char *response, int length);
    static void onKeyEvent(rfbBool down, rfbKeySym keySym, rfbClientPtr cl);
    static void onPointerEvent(int buttonMask, int x, int y, rfbClientPtr cl);
    static int onSetDesktopSize(int width, int height, int numScreens, rfbExtDesktopScreen *screens, rfbClientPtr cl);
    static void onCutText(char *str, int len, rfbClientPtr cl);
#ifdef LIBVNCSERVER_HAVE_LIBZ
    static void onCutTextUtf8(char *str, int len, rfbClientPtr cl);
#endif
    static rfbBool onQemuNewClient(rfbClientPtr cl, void **data);
    static rfbBool onQemuEnablePseudoEncoding(rfbClientPtr cl, void **data, int encodingNumber);
    static rfbBool onQemuHandleMessage(rfbClientPtr cl, void *data, const rfbClientToServerMsg *message);

    const QByteArray m_desktopName;
    const bool m_qemuExtendedKeys;
    QByteArray m_password;
    char *m_passwordList[2] = {m_password.data(), nullptr};
    std::vector<char> m_framebuffer;
    rfbScreenInfoPtr m_screen = nullptr;
    rfbClientPtr m_client = nullptr;
    QSocketNotifier *m_notifier = nullptr;
    int m_connectionCount = 0;
    bool m_qemuAckPending = false;
};

#endif
