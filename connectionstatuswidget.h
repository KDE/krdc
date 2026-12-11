/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef CONNECTIONSTATUSWIDGET_H
#define CONNECTIONSTATUSWIDGET_H

#include "connectionerror.h"
#include "remoteview.h"

#include <QElapsedTimer>
#include <QList>
#include <QUrl>
#include <QWidget>

class KBusyIndicatorWidget;
class QCheckBox;
class QHBoxLayout;
class QHostInfo;
class QLabel;
class QPushButton;
class QScrollArea;
class QTimer;
class QVBoxLayout;
class StageIcon;

/**
 * Connection progress and failures, shown as a checklist of the connection steps.
 */
class ConnectionStatusWidget : public QWidget
{
    Q_OBJECT
public:
    ConnectionStatusWidget(const QUrl &url, bool sshTunnel, QWidget *parent);
    ~ConnectionStatusWidget() override;

    void setStatus(RemoteView::RemoteStatus status);
    void setError(const ConnectionError &error);
    /// Show that an established connection dropped and the backend is restoring it.
    void setReconnecting(bool reconnecting, const QString &details);
    bool hasError() const;
    bool hasFatalError() const;
    /// Whether the current error describes an ended session or a lost connection.
    bool sessionDisconnected() const;
    /// Whether the connection reached Connected at some point.
    bool wasConnected() const;
    /// The address the connection was opened with; it names the host's settings group.
    QUrl url() const;

    /// Applies the host's setting after an error that reconnecting may get past: counts down, then emits autoReconnectRequested().
    void setAutoReconnect(bool enabled);
    void stopReconnectCountdown();
    /// Which automatic attempt this connection is, counting from 1; 0 when the user started it or once it connected.
    void setReconnectAttempt(int attempt);
    int reconnectAttempt() const;

Q_SIGNALS:
    void cancelRequested();
    void retryRequested();
    void editAddressRequested();
    void editSettingsRequested();
    void closeRequested();
    void autoReconnectToggled(bool enabled);
    /// The countdown finished, or the user chose to reconnect now.
    void autoReconnectRequested();

private:
    enum class State {
        Pending,
        Active,
        Done,
        Failed,
        Hidden,
    };

    struct Row {
        ConnectionError::Stage stage;
        State state = State::Pending;
        QWidget *container = nullptr;
        StageIcon *icon = nullptr;
        KBusyIndicatorWidget *busy = nullptr;
        QLabel *title = nullptr;
        QLabel *body = nullptr;
        QVBoxLayout *textLayout = nullptr;
    };

    Row *row(ConnectionError::Stage stage);
    Row *addRow(ConnectionError::Stage stage, int position = -1);
    void setRowState(Row *row, State state);
    void advanceTo(ConnectionError::Stage stage);
    QString activeTitle(ConnectionError::Stage stage) const;
    QString doneTitle(ConnectionError::Stage stage) const;
    QString doneBody(ConnectionError::Stage stage) const;
    bool observed(ConnectionError::Stage stage, ConnectionError::Stage failedStage) const;
    void hostLookedUp(const QHostInfo &info);
    void log(const QString &event);
    QString diagnostics() const;
    void settleLayout();
    void updateDetailsButton();
    void clearButtons();
    bool canReconnectAutomatically() const;
    void startReconnectCountdown();
    void requestAutoReconnect();
    void updateErrorButtons();
    void stopReconnecting();
    void updateCountdown();
    QPushButton *addButton(const QString &text, const QString &icon, void (ConnectionStatusWidget::*signal)());

    QUrl m_url;
    bool m_sshTunnel;
    QString m_resolvedAddress;
    int m_lookupId = -1;
    bool m_hasError = false;
    int m_reached = -1; // furthest RemoteView::RemoteStatus seen while connecting
    ConnectionError m_error;

    QElapsedTimer m_elapsed;
    QStringList m_timeline;

    QList<Row *> m_rows;
    QLabel *m_heading;
    QVBoxLayout *m_rowsLayout;
    QWidget *m_content;
    QScrollArea *m_scrollArea;
    QWidget *m_errorExtras;
    QLabel *m_guidance;
    QPushButton *m_detailsButton;
    QPushButton *m_copyDiagnosticsButton;
    QWidget *m_details;
    QLabel *m_technicalDetails;
    QWidget *m_buttons;
    QHBoxLayout *m_buttonsLayout;
    QVBoxLayout *m_extrasLayout;

    QLabel *m_countdownLabel;
    QCheckBox *m_autoReconnectCheckBox;
    QTimer *m_countdownTimer;
    int m_countdownRemaining = 0;
    int m_reconnectAttempt = 0;
    bool m_reconnectStopped = false;
};

#endif
