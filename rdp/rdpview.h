/*
    SPDX-FileCopyrightText: 2002 Arend van Beelen jr. <arend@auton.nl>
    SPDX-FileCopyrightText: 2007 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2023 Arjen Hiemstra <ahiemstra@heimr.nl>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef RDPVIEW_H
#define RDPVIEW_H

#include "rdpsession.h"
#include "remoteview.h"

#include "rdphostsettings.h"

#include <QCursor>
#include <QDialog>
#include <QHash>
#include <QPoint>
#include <QPointer>
#include <QRectF>
#include <QUrl>

#include <optional>

#define TCP_PORT_RDP 3389

class KNotification;
class QMimeData;
class QResizeEvent;
class RdpMonitorView;

class RdpView : public RemoteView
{
    Q_OBJECT

public:
    explicit RdpView(QWidget *parent = nullptr,
                     const QUrl &url = QUrl(),
                     KConfigGroup configGroup = KConfigGroup(),
                     const QString &user = QString(),
                     const QString &domain = QString(),
                     const QString &password = QString());

    ~RdpView() override;

    // functions regarding the window
    QSize framebufferSize() override; // returns the size of the remote view
    QSize sizeHint() const override; // returns the suggested size

    bool isQuitting() const override; // are we currently closing the connection?

    HostSettings *hostSettings() override;

    bool supportsScaling() const override;
    bool supportsLocalCursor() const override;
    bool supportsViewOnly() const override;
    bool supportsClipboardSharing() const override;

    void showLocalCursor(LocalCursorState state) override;
    bool scaling() const override;
    void enableScaling(bool scale) override;
    qreal currentZoom() const override;
    void switchFullscreen(bool on) override;
    void setFullscreenMinimized(bool minimized) override;

    QPixmap takeScreenshot() override;
    void updateConfiguration() override;

public Q_SLOTS:
    void setViewOnly(bool viewOnly) override;
    void scaleResize(int w, int h) override;
    void onAuthRequested();
    void onGatewayAuthRequested(const QString &user, const QString &domain);
    void onVerifyCertificate(const QString &certificate, bool gateway);
    void onVerifyChangedCertificate(const QString &oldCertificate, const QString &newCertificate, bool gateway);
    void onGatewayConsentRequested(const QString &message);
    void onGatewayMessageReceived(const QString &message);
    void onLogonError(const QString &error);
    void setRemoteCursor(const QCursor cursor);
    void setRemoteCursorPosition(QPoint position);

protected:
    bool startConnection() override;
    void startQuittingConnection() override;

    QSize initialSize();

    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;
    void handleKeyEvent(QKeyEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;
    bool typeCharacter(char32_t character) override;
    void handleWheelEvent(QWheelEvent *event) override;
    void handleMouseEvent(QMouseEvent *event) override;
    void handleLocalClipboardChanged(const QMimeData *data) override;
    void focusInEvent(QFocusEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    bool hasInputFocus() const override;

private:
    void onRectangleUpdated(const QRect &remoteRect, const QSize &remoteSize);
    void handleError(unsigned int error);
    void updateClipboardExchange();
    void updateRemoteCursor();
    void localPointerUsed();
    void sendKeyAsText(QKeyEvent *event);
    bool sendTextOf(const QKeyEvent *event);
    static quint32 usScanCode(const QKeyEvent *event);
    QRectF remoteCursorRect() const;

    QString m_name;
    QString m_user;
    QString m_domain;
    QString m_password;
    bool m_savePassword = false;
    bool m_passwordFromWallet = false;
    bool m_retryLogin = false;
    ConnectionError m_retryLoginError;
    void readLoginPassword();
    void readOutputScaleFactors();
    void readGatewayPassword();
    void startSession();
    void refuseServerAddress(const QString &message);
    void askForLogin(bool savedPasswordRejected = false);
    void confirmCertificate(const QString &title, const QString &question, const QString &details);
    void cancelConnection();
    QPointer<QDialog> m_prompt;
    QPointer<KNotification> m_gatewayNotification;
    RdpSession::Login m_enteredGatewayLogin;
    bool m_saveGatewayPassword = false;
    QString passwordKey() const;
    QString gatewayPasswordKey() const;
    //
    bool m_quitting = false;

    std::unique_ptr<RdpHostSettings> m_hostSettings;
    std::shared_ptr<RdpSession> m_session;

    // The scan code sent for each key held down by its own scan code, 0 if none was sent
    QHash<quint32, quint32> m_sentScanCodes;

    QCursor m_remoteCursor;
    std::optional<QPoint> m_remoteCursorPosition;

    void createMonitorWindows();
    void destroyMonitorWindows();
    void updateMonitorViewCursors();
    void restoreMonitorWindowsIfNeeded();
    void showMonitorWindowFullScreen(QWidget *window);
    QRect primaryMonitorRect() const;
    QList<QWidget *> m_monitorWindows;
    QHash<QWidget *, QPointer<QScreen>> m_monitorScreens;
    QPointer<QScreen> m_primaryScreen;
    QRect m_fullscreenMonitorRect;
    bool m_monitorWindowsMinimized = false;
};

#endif
