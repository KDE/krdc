/*
    SPDX-FileCopyrightText: 2002 Arend van Beelen jr. <arend@auton.nl>
    SPDX-FileCopyrightText: 2007-2012 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2012 AceLan Kao <acelan@acelan.idv.tw>
    SPDX-FileCopyrighttext: 2026 Kai Uwe Broulik <kde@broulik.de>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "rdpview.h"

#include "krdc_debug.h"
#include "rdpcursor.h"

#include <algorithm>

#include <KMessageDialog>
#include <KPasswordDialog>
#include <KShell>
#include <KWindowSystem>

#include <QApplication>
#include <QChar>
#include <QDir>
#include <QEvent>
#include <QInputDialog>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QSet>
#include <QTimer>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <QWindow>

#ifdef HAVE_KSCREEN
#include <KScreen/Config>
#include <KScreen/GetConfigOperation>
#include <KScreen/Output>
#endif

#include "rdpmonitorview.h"

static QUrl urlWithLogin(QUrl url, const QString &user, const QString &domain)
{
    // A null username removes the user info; an empty one leaves an '@' in the URL.
    url.setUserName(user.isEmpty() ? QString() : user);
    QUrlQuery query(url);
    const bool hasDomainItem = query.hasQueryItem(QStringLiteral("domain"));
    query.removeQueryItem(QStringLiteral("domain"));
    if (!domain.isEmpty()) {
        query.addQueryItem(QStringLiteral("domain"), domain);
    } else if (hasDomainItem) {
        // Keep an empty domain= query item: the presence of the query is what
        // disables the legacy DOMAIN\user username splitting when this URL is
        // reloaded from a bookmark.
        query.addQueryItem(QStringLiteral("domain"), QStringLiteral(""));
    }
    url.setQuery(query);
    return url;
}

RdpView::RdpView(QWidget *parent, const QUrl &url, KConfigGroup configGroup, const QString &user, const QString &domain, const QString &password)
    : RemoteView(parent)
    , m_user(user)
    , m_domain(domain)
    , m_password(password)
{
    m_url = url;
    m_host = url.host();
    m_port = url.port();

    if (m_user.isEmpty() && !m_url.userName().isEmpty()) {
        m_user = m_url.userName();
    }

    if (m_domain.isEmpty()) {
        if (m_url.hasQuery()) {
            QUrlQuery query(m_url);
            QString queryDomain = query.queryItemValue(QStringLiteral("domain"));
            if (!queryDomain.isEmpty()) {
                m_domain = queryDomain;
            }
        } else {
            // convert legacy DOMAIN\\user@host URLs
            QStringList splitted = m_user.split(QChar::fromLatin1('\\'));
            if (splitted.size() == 2) {
                m_domain = splitted[0];
                m_user = splitted[1];
            }
        }
    }

    if (m_password.isEmpty() && !m_url.password().isEmpty()) {
        m_password = m_url.password();
    }

    if (m_port <= 0) {
        m_port = TCP_PORT_RDP;
    }

    m_hostPreferences = std::make_unique<RdpHostPreferences>(configGroup);
}

RdpView::~RdpView()
{
    startQuitting();
}

QSize RdpView::framebufferSize()
{
    if (m_session) {
        return m_session->size();
    }

    return QSize{};
}

void RdpView::scaleResize(int w, int h)
{
    RemoteView::scaleResize(w, h);

    // handle window resizes
    resize(sizeHint());

    if (m_session) {
        // Zoom only changes the displayed size, the resolution follows the window
        m_session->sendResizeEvent(QSize(w, h) * m_session->outputScale());
    }
}

QSize RdpView::sizeHint() const
{
    if (!m_session) {
        return QSize{};
    }

    const QSize remoteSize = m_fullscreenMonitorRect.isEmpty() ? m_session->size() : m_fullscreenMonitorRect.size();

    // when parent is resized and scaling is enabled, resize the view, preserving aspect ratio
    if (m_hostPreferences->scaleToSize() && parentWidget()) {
        return remoteSize.scaled(parentWidget()->size(), Qt::KeepAspectRatio);
    }

    return remoteSize * (m_zoom / m_session->outputScale());
}

void RdpView::startQuittingConnection()
{
    if (m_quitting) {
        return; // ignore repeated triggers
    }

    qCDebug(KRDC) << "Stopping RDP session";
    m_quitting = true;

    if (m_prompt) {
        m_prompt->close();
    }

    unpressModifiers();

    destroyMonitorWindows();

    if (m_session) {
        if (m_session->state() == RdpSession::State::Running) {
            m_session->stop();
        } else {
            RdpSession::stopInBackground(m_session);
        }
    }

    qCDebug(KRDC) << "RDP session stopped";
    Q_EMIT disconnected();
    setStatus(Disconnected);
}

bool RdpView::isQuitting() const
{
    return m_quitting;
}

// Hosts whose saved gateway login the gateway refused, so that connecting again asks for a new one
// instead of repeating it, which could lock the account.
static QSet<QString> s_refusedGatewayLogins;

bool RdpView::startConnection()
{
    // The last reference can be released by the background stop task.
    m_session = std::shared_ptr<RdpSession>(new RdpSession(this), [](RdpSession *session) {
        session->deleteLater();
    });
    m_session->setHostPreferences(m_hostPreferences.get());
    m_session->setHost(m_host);
    m_session->setPort(m_port);
    m_session->setUser(m_user);
    m_session->setDomain(m_domain);

    m_session->setSize(initialSize());

    connect(m_session.get(), &RdpSession::sizeChanged, this, [this]() {
        resize(sizeHint());
        qCDebug(KRDC) << "freerdp resized rdp view" << sizeHint();
        if (m_hostPreferences->resolution() != RdpHostPreferences::Resolution::MatchWindow
            && m_hostPreferences->resolution() != RdpHostPreferences::Resolution::FixedWindow) {
            Q_EMIT framebufferSizeChanged(width(), height());
        }
    });
    connect(m_session.get(), &RdpSession::rectangleUpdated, this, &RdpView::onRectangleUpdated);
    connect(m_session.get(), &RdpSession::stateChanged, this, [this]() {
        if (m_quitting) {
            return;
        }

        switch (m_session->state()) {
        case RdpSession::State::Starting:
            // Starts before connecting, so it is no evidence of reaching the server.
            break;
        case RdpSession::State::Connected:
            setStatus(Preparing);
            break;
        case RdpSession::State::Running:
            if (m_savePassword) {
                m_savePassword = false;
                saveWalletPasswordForKey(passwordKey(), m_password);
            }
            if (m_hostPreferences->resolution() == RdpHostPreferences::Resolution::AllScreens) {
                QScreen *primaryScreen = nullptr;
                const auto screens = QGuiApplication::screens();
                for (const auto &monitor : m_session->monitors()) {
                    if (monitor.primary && monitor.id >= 0 && monitor.id < screens.size()) {
                        primaryScreen = screens.at(monitor.id);
                        break;
                    }
                }
                m_primaryScreen = primaryScreen;
                Q_EMIT fullScreenRequested(primaryScreen);

                // The main window may already have entered full screen while
                // the connection was being established. In that case the
                // monitor geometry was not available to switchFullscreen().
                if (window()->isFullScreen() && m_fullscreenMonitorRect.isEmpty()) {
                    switchFullscreen(true);
                }
            }
            s_refusedGatewayLogins.remove(gatewayPasswordKey());
            if (m_saveGatewayPassword) {
                m_saveGatewayPassword = false;
                m_hostPreferences->setGatewayUsername(m_enteredGatewayLogin.user);
                m_hostPreferences->setGatewayDomain(m_enteredGatewayLogin.domain);
                const QString key = gatewayPasswordKey();
                const QString previousPassword = m_hostPreferences->gatewayPassword();
                saveWalletPasswordForKey(key, m_enteredGatewayLogin.password, [this, key, previousPassword]() {
                    if (m_quitting || m_session->state() != RdpSession::State::Running) {
                        return;
                    }
                    // Preserve any settings edited while the write was pending.
                    if (gatewayPasswordKey() == key && m_hostPreferences->gatewayPassword() == previousPassword) {
                        m_hostPreferences->setGatewayPassword(QString());
                    }
                });
            }
            m_enteredGatewayLogin = {};
            setStatus(Connected);
            break;
        case RdpSession::State::Closed:
            m_savePassword = false;
            m_saveGatewayPassword = false;
            m_enteredGatewayLogin = {};
            if (m_retryLogin) {
                m_retryLogin = false;
                askForLogin(true);
                break;
            }
            Q_EMIT disconnected();
            setStatus(Disconnected);
            break;
        default:
            break;
        }
    });
    connect(m_session.get(), &RdpSession::errorMessage, this, &RdpView::handleError);
    connect(m_session.get(), &RdpSession::onLogonError, this, &RdpView::onLogonError);
    connect(m_session.get(), &RdpSession::onAuthRequested, this, &RdpView::onAuthRequested);
    connect(m_session.get(), &RdpSession::onGatewayAuthRequested, this, &RdpView::onGatewayAuthRequested);
    connect(m_session.get(), &RdpSession::onVerifyCertificate, this, &RdpView::onVerifyCertificate);
    connect(m_session.get(), &RdpSession::onVerifyChangedCertificate, this, &RdpView::onVerifyChangedCertificate);

    connect(m_session.get(), &RdpSession::cursorChanged, this, &RdpView::setRemoteCursor);
    connect(m_session.get(), &RdpSession::cursorPositionChanged, this, &RdpView::setRemoteCursorPosition);

    setStatus(RdpView::Connecting);
    readLoginPassword();
    return true;
}

void RdpView::readLoginPassword()
{
    m_passwordFromWallet = false;
    if (!m_password.isEmpty()) {
        m_session->setPassword(m_password);
        readOutputScaleFactors();
        return;
    }
    readWalletPasswordForKey(passwordKey(), [this](const QString &password) {
        m_passwordFromWallet = !password.isEmpty();
        m_session->setPassword(password);
        readOutputScaleFactors();
    });
}

void RdpView::readOutputScaleFactors()
{
#ifdef HAVE_KSCREEN
    // Deletes itself when finished
    auto *operation = new KScreen::GetConfigOperation(KScreen::ConfigOperation::NoEDID);
    connect(operation, &KScreen::ConfigOperation::finished, this, [this, operation]() {
        if (m_quitting) {
            return;
        }

        QHash<QString, qreal> scaleFactors;
        if (operation->hasError()) {
            qCWarning(KRDC) << "Unable to read output scale factors from KScreen:" << operation->errorString();
        } else if (const auto config = operation->config()) {
            for (const auto &output : config->outputs()) {
                if (output && output->isConnected() && output->isEnabled()) {
                    scaleFactors.insert(output->name(), output->scale());
                }
            }
        }
        m_session->setOutputScaleFactors(scaleFactors);
        readGatewayPassword();
    });
#else
    readGatewayPassword();
#endif
}

// Read last, as the gateway can change in the host settings during a read.
void RdpView::readGatewayPassword()
{
    if (!m_hostPreferences->useGateway() || !passwordStorageEnabled()) {
        startSession();
        return;
    }
    if (const QString password = m_hostPreferences->gatewayPassword(); !password.isEmpty()) {
        m_session->setSavedGatewayPassword(password);
        startSession();
        return;
    }
    const QString key = gatewayPasswordKey();
    readWalletPasswordForKey(key, [this, key](const QString &password) {
        // Don't send it to another gateway.
        if (gatewayPasswordKey() == key) {
            m_session->setSavedGatewayPassword(password);
        }
        startSession();
    });
}

void RdpView::startSession()
{
    // Another tab's login may have been refused during a read.
    m_session->setIgnoreSavedGatewayPassword(s_refusedGatewayLogins.contains(gatewayPasswordKey()));
    if (!m_session->start()) {
        Q_EMIT disconnected();
        return;
    }

    // Lets Qt compose dead keys, see inputMethodEvent()
    setAttribute(Qt::WA_InputMethodEnabled, m_session->sendsText());
    setInputMethodHints(Qt::ImhSensitiveData | Qt::ImhNoPredictiveText);
}

void RdpView::cancelConnection()
{
    setCanceledByUser();
    startQuitting();
}

void RdpView::onAuthRequested()
{
    if (m_quitting) {
        return;
    }

    askForLogin();
}

void RdpView::askForLogin(bool savedPasswordRejected)
{
    m_savePassword = false;
    setStatus(Authenticating);

    auto *dialog = new KPasswordDialog(this,
                                       KPasswordDialog::ShowUsernameLine | KPasswordDialog::ShowDomainLine
                                           | (passwordStorageEnabled() ? KPasswordDialog::ShowKeepPassword : KPasswordDialog::NoFlags));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    m_prompt = dialog;
    initializePasswordDialog(*dialog);
    // Without its own user name, the gateway uses this login too.
    const bool sharedWithGateway = m_hostPreferences->useGateway() && m_hostPreferences->gatewayUsername().isEmpty();
    dialog->setPrompt(sharedWithGateway ? i18nc("@label", "Access to the gateway and this system requires a username and password.")
                                        : i18nc("@label", "Access to this system requires a username and password."));
    dialog->setUsername(m_user);
    dialog->setDomain(m_domain);
    dialog->setPassword(m_password);
    if (savedPasswordRejected) {
        dialog->setKeepPassword(true);
        dialog->showErrorMessage(i18nc("@info", "The saved password was not accepted."), KPasswordDialog::PasswordError);
    }

    connect(dialog, &QDialog::finished, this, [this, dialog, savedPasswordRejected](int result) {
        if (m_quitting) {
            return;
        }
        if (result != QDialog::Accepted) {
            if (savedPasswordRejected) {
                reportError(m_retryLoginError);
                Q_EMIT disconnected();
                setStatus(Disconnected);
            } else {
                cancelConnection();
            }
            return;
        }

        m_user = dialog->username();
        m_domain = dialog->domain();
        m_password = dialog->password();

        // update m_url so it gets saved correctly
        m_url = urlWithLogin(m_url, m_user, m_domain);

        m_savePassword = acceptPasswordDialog(*dialog);

        if (savedPasswordRejected) {
            RdpSession::stopInBackground(m_session);
            startConnection();
        } else {
            m_session->provideLogin({m_user, m_domain, m_password});
        }
    });
    dialog->open();
}

// rdp://DOMAIN\user@host and rdp://user@host?domain=DOMAIN share one saved password.
QString RdpView::passwordKey() const
{
    return urlWithLogin(m_url, m_user, m_domain).toDisplayString(QUrl::StripTrailingSlash);
}

QString RdpView::gatewayPasswordKey() const
{
    return QStringLiteral("GATEWAY") + passwordKey() + QLatin1Char('/') + m_hostPreferences->gatewayServer();
}

void RdpView::onGatewayAuthRequested(const QString &user, const QString &domain)
{
    if (m_quitting) {
        return;
    }

    m_saveGatewayPassword = false;
    m_enteredGatewayLogin = {};
    setStatus(Authenticating);

    auto *dialog = new KPasswordDialog(this,
                                       KPasswordDialog::ShowUsernameLine | KPasswordDialog::ShowDomainLine
                                           | (passwordStorageEnabled() ? KPasswordDialog::ShowKeepPassword : KPasswordDialog::NoFlags));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    m_prompt = dialog;
    initializePasswordDialog(*dialog);
    dialog->setPrompt(i18nc("@label %1 is a server address", "Access to the gateway %1 requires a username and password.", m_hostPreferences->gatewayServer()));
    dialog->setUsername(user);
    dialog->setDomain(domain);

    connect(dialog, &QDialog::finished, this, [this, dialog](int result) {
        if (m_quitting) {
            return;
        }
        if (result != QDialog::Accepted) {
            cancelConnection();
            return;
        }

        m_saveGatewayPassword = acceptPasswordDialog(*dialog);
        m_enteredGatewayLogin = {dialog->username(), dialog->domain(), dialog->password()};
        m_session->provideLogin(m_enteredGatewayLogin);
    });
    dialog->open();
}

void RdpView::onVerifyCertificate(const QString &certificate, bool gateway)
{
    confirmCertificate(i18nc("@title:dialog", "Verify Certificate"),
                       gateway ? i18nc("@label", "The certificate for this gateway is unknown. Do you wish to continue?")
                               : i18nc("@label", "The certificate for this system is unknown. Do you wish to continue?"),
                       certificate);
}

void RdpView::onVerifyChangedCertificate(const QString &oldCertificate, const QString &newCertificate, bool gateway)
{
    confirmCertificate(i18nc("@title:dialog", "Certificate has Changed"),
                       gateway ? i18nc("@label", "The certificate for this gateway has changed. Do you wish to continue?")
                               : i18nc("@label", "The certificate for this system has changed. Do you wish to continue?"),
                       i18nc("@label", "Previous certificate:\n%1\nNew Certificate:\n%2", oldCertificate, newCertificate));
}

void RdpView::confirmCertificate(const QString &title, const QString &question, const QString &details)
{
    if (m_quitting) {
        return;
    }

    auto *dialog = new KMessageDialog(KMessageDialog::WarningContinueCancel, question, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    m_prompt = dialog;
    dialog->setCaption(title);
    dialog->setIcon(QIcon::fromTheme(QStringLiteral("view-certficate")));
    dialog->setDetails(details);
    dialog->setDontAskAgainText(i18nc("@label", "Remember this certificate"));
    dialog->setButtons(KStandardGuiItem::cont(), KGuiItem(), KStandardGuiItem::cancel());

    connect(dialog, &QDialog::finished, this, [this, dialog](int result) {
        if (m_quitting) {
            return;
        }
        if (result != KMessageDialog::PrimaryAction) {
            cancelConnection();
            return;
        }
        m_session->provideCertificateResult(dialog->isDontAskAgainChecked() ? RdpSession::CertificateResult::AcceptPermanently
                                                                            : RdpSession::CertificateResult::AcceptTemporarily);
    });
    dialog->open();
}

// Errors of RD Gateway servers, which FreeRDP passes on but has no public names for.
static constexpr unsigned int GatewayNapAccessDenied = 0x800759DB;
static constexpr unsigned int GatewayRapAccessDenied = 0x800759DA;
static constexpr unsigned int GatewayTargetConnectFailed = 0x800759DD;

void RdpView::handleError(const unsigned int error)
{
    using Stage = ConnectionError::Stage;

    switch (error) {
    case FREERDP_ERROR_BASE:
        return; // no error, no need to show an error message
    case FREERDP_ERROR_CONNECT_CANCELLED:
        return; // user canceled connection, no need to show an error message
    default:
        break;
    }

    const QString details = QStringLiteral("%1 (0x%2): %3")
                                .arg(QString::fromUtf8(freerdp_get_last_error_name(error)))
                                .arg(error, 8, 16, QLatin1Char('0'))
                                .arg(QString::fromUtf8(freerdp_get_last_error_string(error)));
    ConnectionError report;

    switch (error) {
    case FREERDP_ERROR_AUTHENTICATION_FAILED:
    case FREERDP_ERROR_CONNECT_LOGON_FAILURE:
    case FREERDP_ERROR_CONNECT_WRONG_PASSWORD:
    case FREERDP_ERROR_CONNECT_NO_OR_MISSING_CREDENTIALS:
        report = ConnectionError::create(Stage::Authentication,
                                         m_user.isEmpty() ? QString() : i18nc("@label", "The credentials for “%1” were not accepted.", m_user),
                                         details);
        if (!m_hostPreferences->gatewayServer().isEmpty()) {
            report.steps << i18nc("@info", "Check the RD Gateway credentials in the host settings.");
        }
        if (m_passwordFromWallet) {
            m_passwordFromWallet = false;
            deleteWalletPasswordForKey(passwordKey());
            // Ask for the new password once the session has closed.
            m_retryLogin = true;
            m_retryLoginError = report;
            return;
        }
        break;
    case FREERDP_ERROR_CONNECT_ACCOUNT_LOCKED_OUT:
    case FREERDP_ERROR_CONNECT_ACCOUNT_EXPIRED:
    case FREERDP_ERROR_CONNECT_ACCOUNT_DISABLED:
    case FREERDP_ERROR_CONNECT_ACCOUNT_RESTRICTION:
    case FREERDP_ERROR_CONNECT_LOGON_TYPE_NOT_GRANTED:
    case FREERDP_ERROR_CONNECT_ACCESS_DENIED:
    case FREERDP_ERROR_CONNECT_CLIENT_REVOKED:
    case FREERDP_ERROR_INSUFFICIENT_PRIVILEGES:
    case FREERDP_ERROR_SERVER_INSUFFICIENT_PRIVILEGES:
        report = ConnectionError::create(Stage::Authentication,
                                         m_user.isEmpty() ? i18nc("@label", "This account may not log in remotely.")
                                                          : i18nc("@label", "“%1” may not log in remotely.", m_user),
                                         details);
        report.title = i18nc("@title connection error", "Access denied");
        // The gateway reports a refused login the same way, and its account can be a different one.
        if (m_hostPreferences->useGateway()) {
            report.message = i18nc("@label", "The gateway or the remote computer refused this login.");
        }
        if (m_hostPreferences->useGateway() && !m_hostPreferences->gatewayUsername().isEmpty()) {
            s_refusedGatewayLogins.insert(gatewayPasswordKey());
        }
        report.steps = {
            i18nc("@info", "Check whether the account is locked, disabled or expired."),
            i18nc("@info",
                  "Ask the administrator of the remote computer to add the account to the Remote Desktop Users group, or log in with a different account."),
        };
        break;
    case FREERDP_ERROR_CONNECT_PASSWORD_EXPIRED:
    case FREERDP_ERROR_CONNECT_PASSWORD_CERTAINLY_EXPIRED:
    case FREERDP_ERROR_CONNECT_PASSWORD_MUST_CHANGE:
    case FREERDP_ERROR_SERVER_FRESH_CREDENTIALS_REQUIRED:
        report =
            ConnectionError::create(Stage::Authentication, i18nc("@label", "The password must be changed before it can be used to log in remotely."), details);
        report.title = i18nc("@title connection error", "Password expired");
        report.steps = {
            i18nc("@info", "Change the password by logging in locally on the remote computer, or ask its administrator to reset it."),
        };
        report.actions = ConnectionError::Retry;
        break;
    case FREERDP_ERROR_CONNECT_KDC_UNREACHABLE:
        report = ConnectionError::create(Stage::Authentication, i18nc("@label", "The Kerberos domain controller could not be reached."), details);
        report.steps = {
            i18nc("@info", "Check the domain you entered when logging in."),
            i18nc("@info", "Connect to the network or VPN of the domain."),
        };
        break;
    case FREERDP_ERROR_DNS_ERROR:
    case FREERDP_ERROR_DNS_NAME_NOT_FOUND:
        report = ConnectionError::create(Stage::NameResolution, i18nc("@label", "No IP address was found for this name."), details);
        break;
    case FREERDP_ERROR_TLS_CONNECT_FAILED:
    case FREERDP_ERROR_SECURITY_NEGO_CONNECT_FAILED:
#ifdef FREERDP_ERROR_CONNECT_HYBRID_REQUIRED_BY_SERVER // FreeRDP >= 3.31
    case FREERDP_ERROR_CONNECT_HYBRID_REQUIRED_BY_SERVER:
#endif
        if (status() == Connected) {
            report = ConnectionError::create(Stage::ConnectionLost, QString(), details);
            break;
        }
        report = ConnectionError::create(Stage::Security, i18nc("@label", "The server and KRDC could not agree on a security protocol."), details);
        // Logging in to a gateway fails with the same error, for example without a domain controller.
        if (m_hostPreferences->useGateway()) {
            report.message = i18nc("@label", "Logging in to the gateway failed, or the server and KRDC could not agree on a security protocol.");
        }
        if (!m_hostPreferences->authPkgNtlm()) {
            report.steps.prepend(
                i18nc("@info", "NTLM is turned off for this host. Turn it on in the host settings unless the domain controller can be reached."));
        }
        if (m_hostPreferences->tlsSecLevel() != RdpHostPreferences::TlsSecLevel::Any) {
            report.steps.prepend(i18nc("@info", "Set the TLS security level in the host settings to “Any”. The server may not support the level selected."));
        }
#ifdef FREERDP_ERROR_CONNECT_HYBRID_REQUIRED_BY_SERVER
        if (error == FREERDP_ERROR_CONNECT_HYBRID_REQUIRED_BY_SERVER) {
            report.message = i18nc("@label", "The server requires Network Level Authentication (NLA).");
            report.steps.prepend(i18nc("@info", "Enable NLA in the security settings for this host."));
        }
#endif
        break;
    case FREERDP_ERROR_CONNECT_FAILED:
    case FREERDP_ERROR_CONNECT_TRANSPORT_FAILED:
    case FREERDP_ERROR_MCS_CONNECT_INITIAL_ERROR:
        if (status() == Connected) {
            report = ConnectionError::create(Stage::ConnectionLost, QString(), details);
        } else if (error == FREERDP_ERROR_CONNECT_FAILED) {
            // refused, timed out or unreachable
            report = ConnectionError::networkFailure(ConnectionError::NetworkFailure::Unknown, details);
        } else {
            // opened, then dropped by the server during the handshake
            report = ConnectionError::serverClosedDuringSetup(details);
        }
        if (!m_hostPreferences->gatewayServer().isEmpty()) {
            report.steps << i18nc("@info",
                                  "Check the RD Gateway settings for this host. The gateway “%1” may be unreachable or reject the connection.",
                                  m_hostPreferences->gatewayServer());
        }
        break;
    case FREERDP_ERROR_CONNECT_ACTIVATION_TIMEOUT:
    case FREERDP_ERROR_CONNECT_TARGET_BOOTING:
    case FREERDP_ERROR_LOGON_TIMEOUT:
        report = ConnectionError::create(Stage::Session, i18nc("@label", "The remote computer did not finish starting the session in time."), details);
        report.steps = {i18nc("@info", "The remote computer may still be starting up or be under heavy load. Wait a minute, then connect again.")};
        report.actions = ConnectionError::Retry;
        report.transient = true;
        break;
    case GatewayRapAccessDenied:
        report =
            ConnectionError::create(Stage::Authentication, i18nc("@label", "The gateway does not allow this account to connect to “%1”.", m_host), details);
        report.title = i18nc("@title connection error", "Access denied");
        report.steps = {
            i18nc("@info", "Try the full name of the computer. The gateway may only know it by that name."),
            i18nc("@info", "Ask the administrator of the gateway to allow this account and computer in its resource authorization policy."),
        };
        break;
    case GatewayNapAccessDenied:
        report = ConnectionError::create(Stage::Authentication, i18nc("@label", "The gateway does not allow this device to connect."), details);
        report.title = i18nc("@title connection error", "Access denied");
        report.steps = {i18nc("@info", "Ask the administrator of the gateway to check its connection authorization policy.")};
        break;
    case GatewayTargetConnectFailed:
        report = ConnectionError::create(Stage::Network, i18nc("@label", "The gateway could not reach “%1”.", m_host), details);
        report.steps = {
            i18nc("@info", "Make sure the remote computer is running, and that the gateway can reach it by this name."),
        };
        break;
    case FREERDP_ERROR_SERVER_DENIED_CONNECTION:
        report = ConnectionError::create(Stage::Session, i18nc("@label", "It accepted the connection, then refused to start a session."), details);
        report.title = i18nc("@title connection error", "Session refused");
        break;
    case FREERDP_ERROR_PRE_CONNECT_FAILED:
    case FREERDP_ERROR_POST_CONNECT_FAILED:
        report = ConnectionError::create(Stage::Session, i18nc("@label", "The server did not accept the options selected for this host."), details);
        break;
    case FREERDP_ERROR_RPC_INITIATED_DISCONNECT:
        report = ConnectionError::create(Stage::SessionEnded, i18nc("@label", "An administrator or another program disconnected this session."), details);
        report.transient = false;
        break;
    case FREERDP_ERROR_RPC_INITIATED_LOGOFF:
        report = ConnectionError::create(Stage::SessionEnded, i18nc("@label", "An administrator signed this session out."), details);
        report.transient = false;
        break;
    case FREERDP_ERROR_RPC_INITIATED_DISCONNECT_BY_USER:
        report = ConnectionError::create(Stage::SessionEnded, i18nc("@label", "The session was disconnected from the remote computer."), details);
        report.transient = false;
        break;
    case FREERDP_ERROR_LOGOFF_BY_USER:
        // The user signed out in the remote session: close quietly, as when disconnecting here.
        setCanceledByUser();
        return;
    case FREERDP_ERROR_DISCONNECTED_BY_OTHER_CONNECTION:
        report = ConnectionError::create(Stage::SessionEnded, i18nc("@label", "Disconnected because someone else connected to this session."), details);
        report.steps = {i18nc("@info", "Reconnect to take the session back. This disconnects the other user.")};
        // Reconnecting automatically would take the session from them.
        report.transient = false;
        break;
    case FREERDP_ERROR_IDLE_TIMEOUT:
        report = ConnectionError::create(Stage::SessionEnded, i18nc("@label", "The session was closed after being idle for too long."), details);
        report.steps = {i18nc("@info", "Reconnect to continue. The idle time limit is set by the administrator of the server.")};
        report.transient = false;
        break;
    default:
        qCDebug(KRDC) << "Unhandled error" << error;
        report = ConnectionError::create(stageForCurrentStatus(), QString(), details);
        break;
    }

    reportError(report);
}

void RdpView::onLogonError(const QString &error)
{
    ConnectionError report =
        ConnectionError::create(ConnectionError::Stage::Authentication, i18nc("@label", "The remote computer reported a problem while logging in."), error);
    report.steps.prepend(i18nc("@info", "Check that this user may log in to the remote computer, and that the session is not busy."));
    report.fatal = false;
    reportError(report);
}

HostPreferences *RdpView::hostPreferences()
{
    return m_hostPreferences.get();
}

QPixmap RdpView::takeScreenshot()
{
    if (m_session && !m_session->videoBuffer()->isNull()) {
        return QPixmap::fromImage(*m_session->videoBuffer());
    }
    return QPixmap{};
}

bool RdpView::supportsScaling() const
{
    return true;
}

bool RdpView::supportsLocalCursor() const
{
    return true;
}

bool RdpView::supportsViewOnly() const
{
    return true;
}

bool RdpView::supportsClipboardSharing() const
{
    return true;
}

void RdpView::showLocalCursor(LocalCursorState state)
{
    const QRect paintedBefore = remoteCursorRect().toAlignedRect();

    RemoteView::showLocalCursor(state);

    for (QWidget *window : std::as_const(m_monitorWindows)) {
        if (auto *monitorView = window->findChild<RdpMonitorView *>()) {
            monitorView->showLocalCursor(state == CursorOn);
        }
    }

    if (state == CursorOn) {
        // show local cursor, hide remote one
        setCursor(localDefaultCursor());
    } else {
        // hide local cursor, show remote one
        updateRemoteCursor();
    }

    update(paintedBefore | remoteCursorRect().toAlignedRect());
}

void RdpView::setRemoteCursor(const QCursor cursor)
{
    const QRect paintedBefore = remoteCursorRect().toAlignedRect();

    m_remoteCursor = cursor;
    if (m_localCursorState != CursorOn) {
        updateRemoteCursor();
        update(paintedBefore | remoteCursorRect().toAlignedRect());
    }
}

void RdpView::setRemoteCursorPosition(QPoint position)
{
    // A position is one the server moved its cursor to: a server reports those
    // and not the pointer's movement here.
    if (m_remoteCursorPosition == position) {
        return;
    }

    const QRect paintedBefore = remoteCursorRect().toAlignedRect();
    const bool firstPosition = !m_remoteCursorPosition;
    m_remoteCursorPosition = position;
    updateMonitorViewCursors();

    if (m_localCursorState != CursorOn) {
        if (firstPosition) {
            // The cursor is painted until the pointer is next used here, the
            // local one makes way.
            updateRemoteCursor();
        }
        // Where the cursor was and where it is now, not the whole view
        update(paintedBefore | remoteCursorRect().toAlignedRect());
    }
}

void RdpView::updateRemoteCursor()
{
    // When the server has moved its cursor and told where it is, the cursor is
    // painted there, see paintEvent(). Otherwise, and for a cursor that is no
    // image, the local cursor has the remote cursor's shape.
    if (m_remoteCursorPosition && m_localCursorState != CursorOn && !m_remoteCursor.pixmap().isNull()) {
        setCursor(Qt::BlankCursor);
        return;
    }

    if (!m_session) {
        setCursor(m_remoteCursor);
        return;
    }

    const QSize remoteSize = m_fullscreenMonitorRect.isEmpty() ? m_session->size() : m_fullscreenMonitorRect.size();
    if (remoteSize.isEmpty()) {
        setCursor(m_remoteCursor);
        return;
    }

    const qreal sx = width() / static_cast<qreal>(remoteSize.width());
    const qreal sy = height() / static_cast<qreal>(remoteSize.height());
    setCursor(scaledRemoteCursor(m_remoteCursor, qMin(sx, sy), devicePixelRatioF()));
}

QRectF RdpView::remoteCursorRect() const
{
    if (m_localCursorState == CursorOn || !m_remoteCursorPosition || !m_session) {
        return {};
    }

    // The view shows the whole desktop, or the primary monitor's part of it
    // when each monitor has a window of its own.
    const QRect remoteRect = m_fullscreenMonitorRect.isEmpty() ? QRect(QPoint(0, 0), m_session->size()) : m_fullscreenMonitorRect;
    return remoteCursorRectInView(m_remoteCursor, *m_remoteCursorPosition, remoteRect, size());
}

bool RdpView::scaling() const
{
    return m_hostPreferences->scaleToSize();
}

void RdpView::enableScaling(bool scale)
{
    m_hostPreferences->setScaleToSize(scale);
    qCDebug(KRDC) << "Scaling changed" << scale;
    resize(sizeHint());
    update();
}

bool RdpView::typeCharacter(char32_t character)
{
    // Unicode input works on any layout, if the server supports it. Enter and Tab are keys, not text.
    if (m_session && character != U'\n' && character != U'\t' && QChar::isPrint(character) && m_session->sendUnicodeCharacter(character)) {
        return true;
    }
    return RemoteView::typeCharacter(character);
}

qreal RdpView::currentZoom() const
{
    if (!m_session) {
        return RemoteView::currentZoom();
    }

    const QSize remoteSize = m_fullscreenMonitorRect.isEmpty() ? m_session->size() : m_fullscreenMonitorRect.size();
    return remoteSize.isEmpty() ? 1.0 : width() * m_session->outputScale() / remoteSize.width();
}

void RdpView::switchFullscreen(bool on)
{
    if (m_hostPreferences->resolution() != RdpHostPreferences::Resolution::AllScreens) {
        RemoteView::switchFullscreen(on);
        return;
    }

    if (on) {
        m_fullscreenMonitorRect = primaryMonitorRect();
        if (m_monitorWindows.isEmpty()) {
            createMonitorWindows();
        }
    } else {
        destroyMonitorWindows();
        m_fullscreenMonitorRect = {};
    }

    resize(sizeHint());
    update();

    // Recreate shortcut inhibition and keyboard grab only after the target
    // top-level window has changed.
    RemoteView::switchFullscreen(on);
}

void RdpView::setFullscreenMinimized(bool minimized)
{
    if (m_monitorWindowsMinimized == minimized) {
        return;
    }

    // Update this before changing the windows: showFullScreen() generates a
    // WindowStateChange for every monitor and those events must not trigger
    // another group restore.
    m_monitorWindowsMinimized = minimized;
    if (!minimized && m_hostPreferences->resolution() == RdpHostPreferences::Resolution::AllScreens) {
        Q_EMIT fullScreenRequested(m_primaryScreen);
    }
    for (QWidget *window : std::as_const(m_monitorWindows)) {
        if (minimized) {
            window->showMinimized();
        } else {
            showMonitorWindowFullScreen(window);
        }
    }
}

QSize RdpView::initialSize()
{
    switch (m_hostPreferences->resolution()) {
    case RdpHostPreferences::Resolution::Small:
        return QSize{1280, 720};
    case RdpHostPreferences::Resolution::Medium:
        return QSize{1600, 900};
    case RdpHostPreferences::Resolution::Large:
        return QSize{1920, 1080};
    case RdpHostPreferences::Resolution::MatchScreen:
    case RdpHostPreferences::Resolution::AllScreens:
        return window()->windowHandle()->screen()->size();
    case RdpHostPreferences::Resolution::Custom:
        return QSize{m_hostPreferences->width(), m_hostPreferences->height()};
    case RdpHostPreferences::Resolution::MatchWindow:
    case RdpHostPreferences::Resolution::FixedWindow:
    default:
        return parentWidget()->size() * devicePixelRatio();
    }
}

void RdpView::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_localCursorState != CursorOn) {
        updateRemoteCursor();
    }
}

void RdpView::changeEvent(QEvent *event)
{
    RemoteView::changeEvent(event);
    if (event->type() == QEvent::DevicePixelRatioChange && m_localCursorState != CursorOn) {
        updateRemoteCursor();
    }
}

void RdpView::paintEvent(QPaintEvent *event)
{
    if (!m_session || m_session->videoBuffer()->isNull()) {
        return;
    }

    QPainter painter;

    painter.begin(this);
    painter.setClipRect(event->rect());

    const auto &image = *m_session->videoBuffer();

    if (!m_fullscreenMonitorRect.isEmpty()) {
        const QRect sourceRect = m_fullscreenMonitorRect.intersected(image.rect());
        if (!sourceRect.isEmpty()) {
            painter.drawImage(rect(), image, sourceRect);
        }
    } else if (m_hostPreferences->scaleToSize() || !qFuzzyCompare(m_zoom, 1.0)) {
        // Scale while drawing, so only the repainted area is processed
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(QRectF(rect()), image, QRectF(image.rect()));
    } else {
        auto unscaledImage = image;
        unscaledImage.setDevicePixelRatio(m_session->outputScale());
        painter.drawImage(QPoint{0, 0}, unscaledImage);
    }

    if (const QRectF cursorRect = remoteCursorRect(); !cursorRect.isEmpty()) {
        const QPixmap pixmap = m_remoteCursor.pixmap();
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawPixmap(cursorRect, pixmap, QRectF(pixmap.rect()));
    }

    painter.end();
}

void RdpView::handleKeyEvent(QKeyEvent *event)
{
    if (!m_session) {
        return;
    }
    if (m_session->sendsText()) {
        sendKeyAsText(event);
    } else {
        m_session->sendEvent(event, this);
    }
}

void RdpView::sendKeyAsText(QKeyEvent *event)
{
    const quint32 pressed = event->nativeScanCode();
    quint32 scanCode;
    if (event->type() == QEvent::KeyPress) {
        scanCode = sendTextOf(event) ? 0 : usScanCode(event);
        m_sentScanCodes.insert(pressed, scanCode);
    } else {
        scanCode = m_sentScanCodes.contains(pressed) ? m_sentScanCodes.take(pressed) : usScanCode(event);
    }
    if (scanCode) {
        QKeyEvent usEvent(event->type(), event->key(), event->modifiers(), scanCode, event->nativeVirtualKey(), 0, QString(), event->isAutoRepeat());
        m_session->sendEvent(&usEvent, this);
    }
}

bool RdpView::sendTextOf(const QKeyEvent *event)
{
    const QList<uint> characters = event->text().toUcs4();
    // Space also presses buttons, which takes a key
    if (characters.isEmpty() || characters.first() == U' ' || event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) {
        return false;
    }
    return std::ranges::all_of(characters, [this](uint character) {
        return QChar::isPrint(character) && m_session->sendUnicodeCharacter(character);
    });
}

// The server uses the US layout for the keys that are not sent as text, such as in shortcuts.
quint32 RdpView::usScanCode(const QKeyEvent *event)
{
    constexpr quint32 capsLock = 66;
    const int key = event->key();
    const quint32 keysym = event->nativeVirtualKey();

    // AltGr and other keys that only choose the character: ISO_Lock to ISO_Last_Group_Lock, Mode_switch
    const bool levelKey = (keysym >= 0xfe01 && keysym <= 0xfe0f) || (keysym >= 0xfe11 && keysym <= 0xfe13) || keysym == 0xff7e;
    if (levelKey || key == Qt::Key_Multi_key || (key >= Qt::Key_Dead_Grave && key <= Qt::Key_Dead_Longsolidusoverlay)) {
        return 0;
    }

    // Often moved to Caps Lock, by Colemak for example
    if (event->nativeScanCode() == capsLock) {
        switch (key) {
        case Qt::Key_Backspace:
            return 22;
        case Qt::Key_Escape:
            return 9;
        case Qt::Key_Control:
            return 37;
        default:
            break;
        }
    }

    if (key > Qt::Key_Space && key <= Qt::Key_AsciiTilde && !event->modifiers().testFlag(Qt::KeypadModifier)) {
        const bool shiftHeld = event->modifiers().testFlag(Qt::ShiftModifier);
        NativeKey usKey;
        bool shift = false;
        if (usKeyboardKey(shiftHeld ? key : QChar::toLower(uint(key)), &usKey, &shift) && shift == shiftHeld) {
            return usKey.scanCode;
        }
    }
    return event->nativeScanCode();
}

// Characters composed with dead keys, the Compose key or an input method
void RdpView::inputMethodEvent(QInputMethodEvent *event)
{
    if (m_session && !viewOnly()) {
        const QList<uint> characters = event->commitString().toUcs4();
        for (const uint character : characters) {
            typeCharacter(character);
        }
    }
    event->accept();
}

void RdpView::localPointerUsed()
{
    if (!m_remoteCursorPosition) {
        return;
    }

    // The remote cursor is about to be where the local one is, on whichever
    // monitor that is.
    const QRect painted = remoteCursorRect().toAlignedRect();
    m_remoteCursorPosition.reset();
    updateMonitorViewCursors();
    if (m_localCursorState != CursorOn) {
        updateRemoteCursor();
        update(painted);
    }
}

void RdpView::handleMouseEvent(QMouseEvent *event)
{
    localPointerUsed();

    if (m_session) {
        if (m_fullscreenMonitorRect.isEmpty()) {
            m_session->sendEvent(event, this);
        } else {
            m_session->sendEvent(event, this, m_fullscreenMonitorRect);
        }
    }
}

void RdpView::handleWheelEvent(QWheelEvent *event)
{
    localPointerUsed();

    if (m_session) {
        if (m_fullscreenMonitorRect.isEmpty()) {
            m_session->sendEvent(event, this);
        } else {
            m_session->sendEvent(event, this, m_fullscreenMonitorRect);
        }
    }
}

void RdpView::onRectangleUpdated(const QRect &remoteRect, const QSize &remoteSize)
{
    if (!m_fullscreenMonitorRect.isEmpty()) {
        const QRect intersection = remoteRect.intersected(m_fullscreenMonitorRect);
        if (intersection.isEmpty()) {
            return;
        }

        const qreal sx = width() / static_cast<qreal>(m_fullscreenMonitorRect.width());
        const qreal sy = height() / static_cast<qreal>(m_fullscreenMonitorRect.height());
        const QRectF localUpdate{(intersection.x() - m_fullscreenMonitorRect.x()) * sx,
                                 (intersection.y() - m_fullscreenMonitorRect.y()) * sy,
                                 intersection.width() * sx,
                                 intersection.height() * sy};
        update(localUpdate.toAlignedRect());
        return;
    }

    // convert remoteRect based on remoteSize to local widget size()
    auto ratio = (qreal)size().width() / remoteSize.width();
    auto destRect =
        QRect{qFloor(remoteRect.x() * ratio), qFloor(remoteRect.y() * ratio), qCeil(remoteRect.width() * ratio), qCeil(remoteRect.height() * ratio)};
    update(destRect);
}

void RdpView::handleLocalClipboardChanged(const QMimeData *data)
{
    if (m_session) {
        m_session->sendClipboard(data);
    }
}

void RdpView::focusInEvent(QFocusEvent *event)
{
    if (m_session) {
        m_session->syncKeyState();
    }

    RemoteView::focusInEvent(event);
}

bool RdpView::eventFilter(QObject *watched, QEvent *event)
{
    auto *window = qobject_cast<QWidget *>(watched);
    const bool isMonitorWindow = window && m_monitorWindows.contains(window);

    bool scheduleGroupRestore = isMonitorWindow && m_monitorWindowsMinimized && event->type() == QEvent::WindowActivate;
    if (isMonitorWindow && m_monitorWindowsMinimized && event->type() == QEvent::WindowStateChange) {
        const auto *stateEvent = static_cast<QWindowStateChangeEvent *>(event);
        scheduleGroupRestore = stateEvent->oldState() & Qt::WindowMinimized;
    }
    if (scheduleGroupRestore) {
        // Event filters run before QWidget has applied the new window state.
        // Inspect it on the next event-loop iteration instead.
        QTimer::singleShot(0, this, &RdpView::restoreMonitorWindowsIfNeeded);
    }

    if (isMonitorWindow && (event->type() == QEvent::WindowActivate || event->type() == QEvent::WindowDeactivate)) {
        // Monitor windows show the same session, so capture the keyboard
        // there too. Deferred because the active window is not updated yet.
        QTimer::singleShot(0, this, &RdpView::updateKeyboardGrab);
    }
    return RemoteView::eventFilter(watched, event);
}

bool RdpView::hasInputFocus() const
{
    if (RemoteView::hasInputFocus()) {
        return true;
    }
    QWidget *activeWindow = QApplication::activeWindow();
    return activeWindow && m_monitorWindows.contains(activeWindow);
}

void RdpView::restoreMonitorWindowsIfNeeded()
{
    if (!m_monitorWindowsMinimized) {
        return;
    }

    for (const QWidget *window : std::as_const(m_monitorWindows)) {
        if (!(window->windowState() & Qt::WindowMinimized)) {
            setFullscreenMinimized(false);
            return;
        }
    }
}

void RdpView::showMonitorWindowFullScreen(QWidget *window)
{
    if (!window) {
        return;
    }

    if (QScreen *screen = m_monitorScreens.value(window)) {
        window->setScreen(screen);
        window->setGeometry(screen->geometry());
    }
    window->showFullScreen();
}

QRect RdpView::primaryMonitorRect() const
{
    if (!m_session) {
        return {};
    }

    const auto &monitors = m_session->monitors();
    const auto primary = std::find_if(monitors.cbegin(), monitors.cend(), [](const RdpSession::MonitorGeometry &monitor) {
        return monitor.primary;
    });
    return primary == monitors.cend() ? QRect{} : primary->virtualRect;
}

void RdpView::createMonitorWindows()
{
    destroyMonitorWindows();
    m_monitorWindowsMinimized = false;

    if (!m_session) {
        return;
    }

    const auto &monitors = m_session->monitors();
    if (monitors.isEmpty()) {
        return;
    }

    const auto screens = QGuiApplication::screens();

    for (const auto &monitor : monitors) {
        // The primary monitor is rendered by the RdpView embedded in the
        // full-screen KRDC main window.
        if (monitor.primary) {
            continue;
        }

        if (monitor.id < 0 || monitor.id >= screens.size()) {
            continue;
        }

        QScreen *screen = screens.at(monitor.id);
        if (!screen) {
            continue;
        }

        QWidget *window = new QWidget(nullptr, Qt::Window);
        window->setAttribute(Qt::WA_DeleteOnClose);
        window->setWindowTitle(i18nc("@title:window", "KRDC – Screen %1", monitor.id + 1));
        window->installEventFilter(this);

        auto *layout = new QVBoxLayout(window);
        layout->setContentsMargins(0, 0, 0, 0);

        auto *view = new RdpMonitorView(m_session.get(), monitor.virtualRect, window);
        view->installEventFilter(this);
        connect(view, &RdpMonitorView::keyEventReceived, this, [this](QKeyEvent *event) {
            RemoteView::event(event);
        });
        connect(view, &RdpMonitorView::inputMethodEventReceived, this, &RdpView::inputMethodEvent);
        connect(view, &RdpMonitorView::focusLost, this, [this]() {
            unpressKeys();
            unpressModifiers();
        });
        view->setRemoteCursor(m_remoteCursor);
        connect(view, &RdpMonitorView::pointerUsed, this, &RdpView::localPointerUsed);
        view->showLocalCursor(m_localCursorState == CursorOn);
        view->setRemoteCursorPosition(m_remoteCursorPosition);
        layout->addWidget(view);

        window->setScreen(screen);
        window->setGeometry(screen->geometry());
        m_monitorWindows.push_back(window);
        m_monitorScreens.insert(window, screen);
        showMonitorWindowFullScreen(window);
    }
}

void RdpView::updateMonitorViewCursors()
{
    // The cursor is on one monitor, and is painted or not on all of them alike
    for (QWidget *window : std::as_const(m_monitorWindows)) {
        if (auto *monitorView = window->findChild<RdpMonitorView *>()) {
            monitorView->setRemoteCursorPosition(m_remoteCursorPosition);
        }
    }
}

void RdpView::destroyMonitorWindows()
{
    m_monitorWindowsMinimized = false;
    for (QWidget *window : std::as_const(m_monitorWindows)) {
        if (!window) {
            continue;
        }
        window->close();
        window->deleteLater();
    }
    m_monitorWindows.clear();
    m_monitorScreens.clear();
}
