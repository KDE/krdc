/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef VNCCONNECTION_H
#define VNCCONNECTION_H

#include "remoteconnection.h"
#include "vncclientthread.h"
#include "vnchostsettings.h"

#include <QHash>

#include <memory>

class VncConnection : public RemoteConnection
{
    Q_OBJECT

public:
    VncConnection(const QUrl &url, const KConfigGroup &configGroup);
    ~VncConnection() override;

    bool supportsScaling() const override;
    bool supportsLocalCursor() const override;
    bool supportsViewOnly() const override;
    bool supportsClipboardSharing() const override;

    QSize framebufferSize() const override;
    void withFramebuffer(const std::function<void(const QImage &)> &use) override;

    void sendMouseEvent(QMouseEvent *event) override;
    void sendWheelEvent(QWheelEvent *event) override;

    /** Tells the server whether to leave out its cursor, as a local one is shown. */
    void setShowLocalCursor(bool show);

    /** Whether the remote desktop follows the size of the window. */
    bool resizesDesktop() const;
    /** Asks the server for another desktop size, if resizesDesktop(). */
    void requestDesktopSize(const QSize &size);

    VncHostSettings *hostSettings() override;
    void updateConfiguration() override;

Q_SIGNALS:
    /** Emitted when the server takes requestDesktopSize(), though it may still refuse a size. */
    void desktopResizable();
    /** Emitted when the server never shows a cursor. */
    void localCursorNeeded();

protected:
    bool startConnection() override;
    void startQuittingConnection() override;

    void handleKeyEvent(QKeyEvent *event) override;
    bool typeCharacter(char32_t character) override;
    void handleLocalClipboardChanged(const QMimeData *data) override;

private:
    void updateImage();
    void setCut(const QString &text);
    void requestPassword(bool includingUsername);
    void askForPassword(bool includingUsername);
    void outputErrorMessage(VncClientThread::FailureReason reason, const QString &details);

    VncClientThread *m_vncThread;
    std::unique_ptr<VncHostSettings> m_hostSettings;
    bool m_initDone = false;
    QSize m_framebufferSize;
    QSize m_requestedDesktopSize; // invalid until the server takes requests

    bool m_firstPasswordTry = true;
    bool m_savePassword = false;
    QString m_username;
    QString m_password;

    int m_buttonMask = 0;
    int m_wheelRemainderV = 0;
    int m_wheelRemainderH = 0;
    int m_scrollMultiplier = 1;
    struct PressedKey {
        rfbKeySym keysym;
        quint32 keycode;
    };
    QHash<quint32, PressedKey> m_pressedKeys; // by native scan code, to release what was pressed
};

#endif
