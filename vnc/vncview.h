/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef VNCVIEW_H
#define VNCVIEW_H

#include "remoteview.h"
#include "vncclientthread.h"
#include "vnchostsettings.h"

#include <QHash>
#include <QPointer>

#include <memory>

class KPasswordDialog;
class QTimer;

extern "C" {
#include <rfb/rfbclient.h>
}

class VncView : public RemoteView
{
    Q_OBJECT

public:
    explicit VncView(QWidget *parent = nullptr, const QUrl &url = QUrl(), KConfigGroup configGroup = KConfigGroup());
    ~VncView() override;

    QSize framebufferSize() override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
    bool isQuitting() const override;
    bool supportsScaling() const override;
    bool supportsLocalCursor() const override;
    bool supportsViewOnly() const override;
    bool supportsClipboardSharing() const override;
    qreal currentZoom() const override;

    HostSettings *hostSettings() override;

    void showLocalCursor(LocalCursorState state) override;
    void enableScaling(bool scale) override;
    void setViewOnly(bool viewOnly) override;

    void updateConfiguration() override;

public Q_SLOTS:
    void scaleResize(int w, int h) override;

protected:
    bool startConnection() override;
    void startQuittingConnection() override;

    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void handleKeyEvent(QKeyEvent *event) override;
    bool typeCharacter(char32_t character) override;
    void handleWheelEvent(QWheelEvent *event) override;
    void handleMouseEvent(QMouseEvent *event) override;
    void handleLocalClipboardChanged(const QMimeData *data) override;
    void handleDevicePixelRatioChange() override;

private:
    // Sizes the view for the zoom while not scaling
    void applyZoom();
    bool updateFramebufferSize();
    void askForPassword(bool includingUsername);
    // Whether the remote desktop follows the size of the window
    bool resizesDesktop() const;
    void requestDesktopSize();

    VncClientThread *m_vncThread;
    bool m_initDone;
    int m_buttonMask;
    bool m_quitFlag;
    bool m_firstPasswordTry;
    bool m_savePassword = false;
    QString m_username;
    QString m_password;
    QPointer<KPasswordDialog> m_passwordDialog;
    qreal m_horizontalFactor;
    qreal m_verticalFactor;
    QSize m_framebufferSize; // latest remote framebuffer size in pixels
    QSize m_frameSize; // the logical frame size the view was last laid out for
    QSize m_requestedDesktopSize; // invalid until the server takes requests
    QTimer *m_desktopResizeTimer;
    int m_wheelRemainderV;
    int m_wheelRemainderH;
    int m_scrollMultiplier;
    std::unique_ptr<VncHostSettings> m_hostSettings;
    bool m_forceLocalCursor;
    bool m_hasRemoteCursor = false;
    struct PressedKey {
        rfbKeySym keysym;
        quint32 keycode;
    };
    QHash<quint32, PressedKey> m_pressedKeys; // by native scan code, to release what was pressed

private Q_SLOTS:
    void updateImage();
    void setCut(const QString &text);
    void requestPassword(bool includingUsername);
    void outputErrorMessage(VncClientThread::FailureReason reason, const QString &details);
};

#endif
