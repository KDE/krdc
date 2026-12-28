/*
    SPDX-FileCopyrightText: 2002 Arend van Beelen jr. <arend@auton.nl>
    SPDX-FileCopyrightText: 2007-2012 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2012 AceLan Kao <acelan@acelan.idv.tw>
    SPDX-FileCopyrighttext: 2026 Kai Uwe Broulik <kde@broulik.de>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "rdpconnection.h"

#include "krdc_debug.h"
#include "rdperror.h"

#include <algorithm>

#include <KLocalizedString>

#include <QKeyEvent>
#include <QScreen>
#include <QSet>
#include <QUrlQuery>

#ifdef HAVE_KSCREEN
#include <KScreen/Config>
#include <KScreen/GetConfigOperation>
#include <KScreen/Output>
#endif

static QUrl urlWithLogin(QUrl url, const QString &user, const QString &domain)
{
    if (user.isEmpty()) {
        url.setUserName(QString()); // Not an empty one, which leaves an '@' in the URL
    } else if (user != url.userName()) { // The same name could get another encoding
        url.setUserName(user);
    }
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

RdpConnection::RdpConnection(const QUrl &url, const KConfigGroup &configGroup)
    : m_hostSettings(std::make_unique<RdpHostSettings>(configGroup))
{
    m_url = url;
    m_host = url.host();
    m_port = url.port();

    m_user = m_url.userName();

    if (m_url.hasQuery()) {
        m_domain = QUrlQuery(m_url).queryItemValue(QStringLiteral("domain"));
    } else {
        // convert legacy DOMAIN\\user@host URLs
        const QStringList splitted = m_user.split(QLatin1Char('\\'));
        if (splitted.size() == 2) {
            m_domain = splitted[0];
            m_user = splitted[1];
        }
    }

    m_password = m_url.password();

    if (m_port <= 0) {
        m_port = TCP_PORT_RDP;
    }

    connect(this, &RemoteConnection::viewOnlyChanged, this, &RdpConnection::updateClipboardExchange);
}

RdpConnection::~RdpConnection()
{
    startQuitting();
}

QSize RdpConnection::framebufferSize() const
{
    return m_session ? m_session->size() : QSize();
}

void RdpConnection::withFramebuffer(const std::function<void(const QImage &)> &use)
{
    const QImage buffer = m_session ? m_session->videoBuffer() : QImage();
    if (!buffer.isNull()) {
        use(buffer);
    }
}

qreal RdpConnection::outputScale() const
{
    return m_session ? m_session->outputScale() : 1.0;
}

QList<RdpSession::MonitorGeometry> RdpConnection::monitors() const
{
    return m_session ? m_session->monitors() : QList<RdpSession::MonitorGeometry>();
}

void RdpConnection::requestResize(const QSize &size)
{
    if (m_session) {
        m_session->sendResizeEvent(size);
    }
}

void RdpConnection::syncKeyState()
{
    if (m_session) {
        m_session->syncKeyState();
    }
}

bool RdpConnection::sendsText() const
{
    return m_session && m_session->sendsText();
}

void RdpConnection::startQuittingConnection()
{
    qCDebug(KRDC) << "Stopping RDP session";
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

// Hosts whose saved gateway login the gateway refused, so that connecting again asks for a new one
// instead of repeating it, which could lock the account.
Q_GLOBAL_STATIC(QSet<QString>, s_refusedGatewayLogins)

bool RdpConnection::startConnection()
{
    // The last reference can be released by the background stop task.
    m_session = std::shared_ptr<RdpSession>(new RdpSession(this), [](RdpSession *session) {
        session->deleteLater();
    });
    m_session->setHostSettings(m_hostSettings.get());
    updateClipboardExchange();
    m_session->setHost(m_host);
    m_session->setPort(m_port);
    m_session->setUser(m_user);
    m_session->setDomain(m_domain);

    m_session->setSize(initialSize());

    connect(m_session.get(), &RdpSession::sizeChanged, this, &RdpConnection::framebufferResized);
    connect(m_session.get(), &RdpSession::rectangleUpdated, this, [this](const QRect &rectangle) {
        Q_EMIT framebufferUpdated(rectangle);
    });
    connect(m_session.get(), &RdpSession::stateChanged, this, [this]() {
        if (isQuitting()) {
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
            s_refusedGatewayLogins->remove(gatewayPasswordKey());
            if (m_saveGatewayPassword) {
                m_saveGatewayPassword = false;
                m_hostSettings->setGatewayUsername(m_enteredGatewayLogin.user);
                m_hostSettings->setGatewayDomain(m_enteredGatewayLogin.domain);
                const QString key = gatewayPasswordKey();
                const QString previousPassword = m_hostSettings->gatewayPassword();
                saveWalletPasswordForKey(key, m_enteredGatewayLogin.password, [this, key, previousPassword]() {
                    if (isQuitting() || m_session->state() != RdpSession::State::Running) {
                        return;
                    }
                    // Preserve any settings edited while the write was pending.
                    if (gatewayPasswordKey() == key && m_hostSettings->gatewayPassword() == previousPassword) {
                        m_hostSettings->setGatewayPassword(QString());
                    }
                });
            }
            m_enteredGatewayLogin = {};
            Q_EMIT sessionStarted();
            setStatus(Connected);
            break;
        case RdpSession::State::Closed:
            m_savePassword = false;
            m_saveGatewayPassword = false;
            m_enteredGatewayLogin = {};
            if (m_retryLogin) {
                m_retryLogin = false;
                askForLoginAgain();
                break;
            }
            Q_EMIT disconnected();
            setStatus(Disconnected);
            break;
        default:
            break;
        }
    });
    connect(m_session.get(), &RdpSession::errorMessage, this, &RdpConnection::handleError);
    connect(m_session.get(), &RdpSession::onLogonError, this, &RdpConnection::onLogonError);
    connect(m_session.get(), &RdpSession::onAuthRequested, this, &RdpConnection::askForLogin);
    connect(m_session.get(), &RdpSession::onGatewayAuthRequested, this, &RdpConnection::onGatewayAuthRequested);
    connect(m_session.get(), &RdpSession::onVerifyCertificate, this, &RdpConnection::onVerifyCertificate);
    connect(m_session.get(), &RdpSession::onVerifyChangedCertificate, this, &RdpConnection::onVerifyChangedCertificate);
    connect(m_session.get(), &RdpSession::onGatewayConsentRequested, this, [this](const QString &message) {
        if (!isQuitting()) {
            Q_EMIT gatewayConsentRequested(message);
        }
    });
    connect(m_session.get(), &RdpSession::gatewayMessageReceived, this, &RdpConnection::gatewayMessageReceived);

    connect(m_session.get(), &RdpSession::cursorChanged, this, &RdpConnection::cursorChanged);
    connect(m_session.get(), &RdpSession::cursorPositionChanged, this, &RdpConnection::cursorPositionChanged);

    setStatus(Connecting);
    readLoginPassword();
    return true;
}

void RdpConnection::readLoginPassword()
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

void RdpConnection::readOutputScaleFactors()
{
#ifdef HAVE_KSCREEN
    // Deletes itself when finished
    auto *operation = new KScreen::GetConfigOperation(KScreen::ConfigOperation::NoEDID);
    connect(operation, &KScreen::ConfigOperation::finished, this, [this, operation]() {
        if (isQuitting()) {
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
void RdpConnection::readGatewayPassword()
{
    if (!m_hostSettings->useGateway() || !passwordStorageEnabled()) {
        startSession();
        return;
    }
    if (const QString password = m_hostSettings->gatewayPassword(); !password.isEmpty()) {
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

void RdpConnection::startSession()
{
    if (m_hostSettings->useGateway() && RdpHostSettings::parseServerAddress(m_hostSettings->gatewayServer()).isEmpty()) {
        refuseServerAddress(i18nc("@label %1 is a server address", "The gateway address “%1” is not valid.", m_hostSettings->gatewayServer()));
        return;
    }
    if (m_hostSettings->useProxy() && RdpHostSettings::parseServerAddress(m_hostSettings->proxyHost()).isEmpty()) {
        refuseServerAddress(i18nc("@label %1 is a server address", "The proxy address “%1” is not valid.", m_hostSettings->proxyHost()));
        return;
    }

    // Another tab's login may have been refused during a read.
    m_session->setIgnoreSavedGatewayPassword(s_refusedGatewayLogins->contains(gatewayPasswordKey()));
    if (!m_session->start()) {
        Q_EMIT disconnected();
    }
}

// Connecting without the gateway or proxy would send the login somewhere the user did not ask for.
void RdpConnection::refuseServerAddress(const QString &message)
{
    ConnectionError report = ConnectionError::create(ConnectionError::Stage::Network, message);
    report.title = i18nc("@title connection error", "Invalid address");
    report.steps = {i18nc("@info", "Correct the address in the host settings.")};
    report.actions = ConnectionError::EditSettings;
    report.transient = false;
    reportError(report);
    Q_EMIT disconnected();
}

void RdpConnection::askForLogin()
{
    if (isQuitting()) {
        return;
    }

    requestLogin(loginRequest(), [this](const Login &login, bool savePassword) {
        setLogin(login, savePassword);
        m_session->provideLogin(login);
    });
}

void RdpConnection::askForLoginAgain()
{
    LoginRequest request = loginRequest();
    request.error = i18nc("@info", "The saved password was not accepted.");
    request.savePassword = true;
    requestLogin(
        request,
        [this](const Login &login, bool savePassword) {
            setLogin(login, savePassword);
            RdpSession::stopInBackground(m_session);
            startConnection();
        },
        [this] {
            reportError(m_retryLoginError);
            Q_EMIT disconnected();
            setStatus(Disconnected);
        });
}

RemoteConnection::LoginRequest RdpConnection::loginRequest()
{
    m_savePassword = false;
    setStatus(Authenticating);

    LoginRequest request;
    // Without its own user name, the gateway uses this login too.
    const bool sharedWithGateway = m_hostSettings->useGateway() && m_hostSettings->gatewayUsername().isEmpty();
    request.prompt = sharedWithGateway ? i18nc("@label", "Access to the gateway and this system requires a username and password.")
                                       : i18nc("@label", "Access to this system requires a username and password.");
    request.needsUser = true;
    request.needsDomain = true;
    request.login = {m_user, m_domain, m_password};
    return request;
}

void RdpConnection::setLogin(const Login &login, bool savePassword)
{
    m_user = login.user;
    m_domain = login.domain;
    m_password = login.password;
    m_savePassword = savePassword;

    // update m_url so it gets saved correctly
    m_url = urlWithLogin(m_url, m_user, m_domain);
}

// rdp://DOMAIN\user@host and rdp://user@host?domain=DOMAIN share one saved password.
QString RdpConnection::passwordKey() const
{
    // Passwords are saved under the encoding of setUserName(), however the address was entered
    return urlWithLogin(m_url.adjusted(QUrl::RemoveUserInfo), m_user, m_domain).toDisplayString(QUrl::StripTrailingSlash);
}

QString RdpConnection::gatewayPasswordKey() const
{
    return QStringLiteral("GATEWAY") + passwordKey() + QLatin1Char('/') + m_hostSettings->gatewayServer();
}

void RdpConnection::onGatewayAuthRequested(const QString &user, const QString &domain)
{
    if (isQuitting()) {
        return;
    }

    m_saveGatewayPassword = false;
    m_enteredGatewayLogin = {};
    setStatus(Authenticating);

    LoginRequest request;
    request.prompt = i18nc("@label %1 is a server address", "Access to the gateway %1 requires a username and password.", m_hostSettings->gatewayServer());
    request.needsUser = true;
    request.needsDomain = true;
    request.login = {user, domain, QString()};
    requestLogin(request, [this](const Login &login, bool savePassword) {
        m_saveGatewayPassword = savePassword;
        m_enteredGatewayLogin = login;
        m_session->provideLogin(login);
    });
}

void RdpConnection::onVerifyCertificate(const QString &certificate, bool gateway)
{
    confirmCertificate(i18nc("@title:dialog", "Verify Certificate"),
                       gateway ? i18nc("@label", "The certificate for this gateway is unknown. Do you wish to continue?")
                               : i18nc("@label", "The certificate for this system is unknown. Do you wish to continue?"),
                       certificate);
}

void RdpConnection::onVerifyChangedCertificate(const QString &oldCertificate, const QString &newCertificate, bool gateway)
{
    confirmCertificate(i18nc("@title:dialog", "Certificate has Changed"),
                       gateway ? i18nc("@label", "The certificate for this gateway has changed. Do you wish to continue?")
                               : i18nc("@label", "The certificate for this system has changed. Do you wish to continue?"),
                       i18nc("@label", "Previous certificate:\n%1\nNew Certificate:\n%2", oldCertificate, newCertificate));
}

void RdpConnection::confirmCertificate(const QString &title, const QString &question, const QString &details)
{
    if (!isQuitting()) {
        Q_EMIT certificateConfirmationRequested(title, question, details);
    }
}

void RdpConnection::acceptCertificate(bool remember)
{
    if (!isQuitting()) {
        m_session->provideCertificateResult(remember ? RdpSession::CertificateResult::AcceptPermanently : RdpSession::CertificateResult::AcceptTemporarily);
    }
}

void RdpConnection::acceptGatewayConsent()
{
    if (!isQuitting()) {
        m_session->acceptGatewayConsent();
    }
}

void RdpConnection::handleError(const unsigned int error)
{
    switch (error) {
    case FREERDP_ERROR_SUCCESS:
    case FREERDP_ERROR_CONNECT_CANCELLED: // by the user
        return;
    case FREERDP_ERROR_LOGOFF_BY_USER:
        // The user signed out in the remote session: close quietly, as when disconnecting here.
        setCanceledByUser();
        return;
    default:
        break;
    }

    const ConnectionError report = RdpError::describe(error, stageForCurrentStatus(), m_user, m_host, *m_hostSettings);

    if (m_passwordFromWallet && RdpError::isLoginRejected(error)) {
        m_passwordFromWallet = false;
        deleteWalletPasswordForKey(passwordKey());
        // Ask for the new password once the session has closed.
        m_retryLogin = true;
        m_retryLoginError = report;
        return;
    }

    if (RdpError::isAccountRefused(error) && m_hostSettings->useGateway() && !m_hostSettings->gatewayUsername().isEmpty()) {
        s_refusedGatewayLogins->insert(gatewayPasswordKey());
    }

    reportError(report);
}

void RdpConnection::onLogonError(const QString &error)
{
    ConnectionError report =
        ConnectionError::create(ConnectionError::Stage::Authentication, i18nc("@label", "The remote computer reported a problem while logging in."), error);
    report.steps.prepend(i18nc("@info", "Check that this user may log in to the remote computer, and that the session is not busy."));
    report.fatal = false;
    reportError(report);
}

RdpHostSettings *RdpConnection::hostSettings()
{
    return m_hostSettings.get();
}

bool RdpConnection::supportsScaling() const
{
    return true;
}

bool RdpConnection::supportsLocalCursor() const
{
    return true;
}

bool RdpConnection::supportsViewOnly() const
{
    return true;
}

bool RdpConnection::supportsClipboardSharing() const
{
    return true;
}

void RdpConnection::updateConfiguration()
{
    RemoteConnection::updateConfiguration();
    updateClipboardExchange();
}

void RdpConnection::updateClipboardExchange()
{
    if (m_session) {
        m_session->setClipboardExchangeAllowed(m_hostSettings->clipboardSharing() && !viewOnly());
    }
}

bool RdpConnection::typeCharacter(char32_t character)
{
    // Unicode input works on any layout, if the server supports it. Enter and Tab are keys, not text.
    if (m_session && character != U'\n' && character != U'\t' && QChar::isPrint(character) && m_session->sendUnicodeCharacter(character)) {
        return true;
    }
    return RemoteConnection::typeCharacter(character);
}

QSize RdpConnection::initialSize() const
{
    const LocalDisplay display = localDisplay();
    switch (m_hostSettings->resolution()) {
    case RdpHostSettings::Resolution::Small:
        return QSize{1280, 720};
    case RdpHostSettings::Resolution::Medium:
        return QSize{1600, 900};
    case RdpHostSettings::Resolution::Large:
        return QSize{1920, 1080};
    case RdpHostSettings::Resolution::MatchScreen:
    case RdpHostSettings::Resolution::AllScreens:
        return display.screen->size();
    case RdpHostSettings::Resolution::Custom:
        return QSize{m_hostSettings->width(), m_hostSettings->height()};
    case RdpHostSettings::Resolution::MatchWindow:
    case RdpHostSettings::Resolution::FixedWindow:
    default:
        return display.availableSize * display.devicePixelRatio;
    }
}

void RdpConnection::handleKeyEvent(QKeyEvent *event)
{
    if (!m_session) {
        return;
    }
    if (m_session->sendsText()) {
        sendKeyAsText(event);
    } else {
        m_session->sendEvent(event);
    }
}

void RdpConnection::sendKeyAsText(QKeyEvent *event)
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
        m_session->sendEvent(&usEvent);
    }
}

bool RdpConnection::sendTextOf(const QKeyEvent *event)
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
quint32 RdpConnection::usScanCode(const QKeyEvent *event)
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

void RdpConnection::sendComposedText(const QString &text)
{
    if (m_session && !viewOnly()) {
        const QList<uint> characters = text.toUcs4();
        for (const uint character : characters) {
            typeCharacter(character);
        }
    }
}

void RdpConnection::sendMouseEvent(QMouseEvent *event)
{
    if (m_session) {
        m_session->sendEvent(event);
    }
}

void RdpConnection::sendWheelEvent(QWheelEvent *event)
{
    if (m_session) {
        m_session->sendEvent(event);
    }
}

bool RdpConnection::hasTouchChannel() const
{
    return m_session && m_session->hasTouchChannel();
}

bool RdpConnection::sendTouchEvent(int externalId, RdpSession::TouchAction action, QPoint position)
{
    return m_session && !viewOnly() && m_session->sendTouchEvent(externalId, action, position);
}

void RdpConnection::handleLocalClipboardChanged(const QMimeData *data)
{
    if (m_session) {
        m_session->sendClipboard(data);
    }
}
