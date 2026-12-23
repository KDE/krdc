/*
    SPDX-FileCopyrightText: 2024 KRDC Contributors

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "spiceconnection.h"
#include "evdev_to_xtkbd.h"
#include "krdc_debug.h"

#include <QCursor>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QScreen>
#include <QTimer>
#include <QUrlQuery>

#include <KLocalizedString>

// Default SPICE port
static constexpr int DEFAULT_SPICE_PORT = 5900;

// ---------------------------------------------------------------------------
// Construction / destruction
// ---------------------------------------------------------------------------

SpiceConnection::SpiceConnection(const QUrl &url, const KConfigGroup &configGroup, const std::optional<SpiceFileConnection> &fileConnection)
    : m_spiceSession(nullptr)
    , m_mainChannel(nullptr)
    , m_displayChannel(nullptr)
    , m_cursorChannel(nullptr)
    , m_inputsChannel(nullptr)
    , m_playbackChannel(nullptr)
    , m_resizeTimer(new QTimer(this))
    , m_resolution(SpiceHostSettings::Resolution::MatchWindow)
    , m_enableAudio(false)
    , m_enableMicrophone(false)
    , m_firstMonitorConfig(true)
    , m_displayMarked(false)
    , m_firstPasswordTry(true)
    , m_walletPasswordUsed(false)
    , m_fileConnection(fileConnection)
    , m_buttonMask(0)
    , m_serverMouseMode(false)
    , m_hostSettings(std::make_unique<SpiceHostSettings>(configGroup))
{
    m_url = url;
    m_host = url.host();
    m_port = url.port(DEFAULT_SPICE_PORT);
    if (m_fileConnection) {
        m_host = m_fileConnection->host;
        m_port = m_fileConnection->tlsPort > 0 ? m_fileConnection->tlsPort : m_fileConnection->port;
    }

    // Debounce resize: send monitor config 500 ms after the user stops dragging.
    m_resizeTimer->setSingleShot(true);
    m_resizeTimer->setInterval(500);
    connect(m_resizeTimer, &QTimer::timeout, this, &SpiceConnection::sendMonitorConfig);
}

SpiceConnection::~SpiceConnection()
{
    startQuitting();
}

// ---------------------------------------------------------------------------
// RemoteConnection interface
// ---------------------------------------------------------------------------

bool SpiceConnection::startConnection()
{
    setStatus(Connecting);

    // A history entry or remembered session of a file connection: the details were never saved.
    if (!m_fileConnection && QUrlQuery(m_url).hasQueryItem(SpiceFileConnection::UrlQueryKey)) {
        ConnectionError error = ConnectionError::create(ConnectionError::Stage::Session, i18nc("@label", "This connection needs its connection file."));
        error.steps.prepend(i18nc("@info", "Open a new .vv file for this virtual machine."));
        reportError(error);
        setStatus(Disconnected);
        return false;
    }

    m_spiceSession = spice_session_new();

    if (m_fileConnection) {
        applyFileConnection();
    } else {
        const QByteArray hostBytes = m_host.toUtf8();
        const QByteArray portBytes = QByteArray::number(m_port);

        g_object_set(m_spiceSession, "host", hostBytes.constData(), "port", portBytes.constData(), nullptr);
    }

    // Wire audio to the system backend (GStreamer/PulseAudio via spice-client-glib).
    // spice_audio_get() is a session-scoped singleton; it registers itself on the
    // session and is freed automatically when the session is unreffed.
    m_enableAudio = m_hostSettings->enableAudio();
    m_enableMicrophone = m_hostSettings->enableMicrophone();
    g_object_set(m_spiceSession, "enable-audio", gboolean(m_enableAudio || m_enableMicrophone), nullptr);
    if (m_enableAudio || m_enableMicrophone) {
        if (!spice_audio_get(m_spiceSession, nullptr)) {
            qCWarning(KRDC) << "SPICE: could not initialize the audio backend";
        }
    }

    if (const int compression = m_hostSettings->imageCompression()) {
        g_object_set(m_spiceSession, "preferred-compression", compression, nullptr);
    }

    // A fixed resolution is requested once the guest agent is available; otherwise requestSize() follows the window.
    applyResolutionSetting();
    m_pendingResize = m_fixedSize;

    connectSession();

    if (!spice_session_connect(m_spiceSession)) {
        qCWarning(KRDC) << "SPICE: spice_session_connect() failed for" << m_host << m_port;
        reportError(ConnectionError::networkFailure(ConnectionError::NetworkFailure::Unknown));
        setStatus(Disconnected);
        disconnectSession();
        g_object_unref(m_spiceSession);
        m_spiceSession = nullptr;
        return false;
    }

    return true;
}

void SpiceConnection::applyFileConnection()
{
    g_object_set(m_spiceSession, "host", m_fileConnection->host.toUtf8().constData(), nullptr);
    // With a TLS port, leave out the plain one: connecting to it would skip the certificate checks.
    if (m_fileConnection->tlsPort > 0) {
        g_object_set(m_spiceSession, "tls-port", QByteArray::number(m_fileConnection->tlsPort).constData(), nullptr);
    } else {
        g_object_set(m_spiceSession, "port", QByteArray::number(m_fileConnection->port).constData(), nullptr);
    }
    // A saved password must not go to the host and proxy that a file names.
    m_firstPasswordTry = false;
    if (!m_fileConnection->password.isEmpty()) {
        g_object_set(m_spiceSession, "password", m_fileConnection->password.toUtf8().constData(), nullptr);
    }
    if (!m_fileConnection->ca.isEmpty()) {
        GByteArray *ca = g_byte_array_new();
        g_byte_array_append(ca, reinterpret_cast<const guint8 *>(m_fileConnection->ca.constData()), m_fileConnection->ca.size());
        g_object_set(m_spiceSession, "ca", ca, nullptr);
        g_byte_array_unref(ca);
    }
    if (!m_fileConnection->certSubject.isEmpty()) {
        g_object_set(m_spiceSession, "cert-subject", m_fileConnection->certSubject.toUtf8().constData(), "verify", SPICE_SESSION_VERIFY_SUBJECT, nullptr);
    }
    if (!m_fileConnection->proxy.isEmpty()) {
        g_object_set(m_spiceSession, "proxy", m_fileConnection->proxy.toUtf8().constData(), nullptr);
    }
}

void SpiceConnection::applyResolutionSetting()
{
    const SpiceHostSettings::Resolution resolution = m_hostSettings->resolution();
    switch (resolution) {
    case SpiceHostSettings::Resolution::Small:
        m_fixedSize = QSize(1280, 720);
        break;
    case SpiceHostSettings::Resolution::Medium:
        m_fixedSize = QSize(1600, 900);
        break;
    case SpiceHostSettings::Resolution::Large:
        m_fixedSize = QSize(1920, 1080);
        break;
    case SpiceHostSettings::Resolution::MatchScreen: {
        const QScreen *screen = localDisplay().screen;
        m_fixedSize = screen->size() * screen->devicePixelRatio();
        break;
    }
    case SpiceHostSettings::Resolution::Custom:
        m_fixedSize = QSize(m_hostSettings->width(), m_hostSettings->height());
        break;
    case SpiceHostSettings::Resolution::FixedWindow:
        // The window size is taken when this resolution is chosen, not on later resizes.
        if (m_resolution != resolution || !m_fixedSize.isValid()) {
            const LocalDisplay display = localDisplay();
            m_fixedSize = display.availableSize * display.devicePixelRatio;
        }
        break;
    case SpiceHostSettings::Resolution::MatchWindow:
        m_fixedSize = QSize();
        break;
    }
    m_resolution = resolution;
}

void SpiceConnection::startQuittingConnection()
{
    m_firstMonitorConfig = true;
    m_lastSentPhysicalSize = QSize();
    m_fixedSize = QSize();
    m_serverMouseMode = false;
    m_resizeTimer->stop();

    if (m_spiceSession) {
        // Disconnect per-channel signals first so that spice_session_disconnect()
        // cannot fire cbChannelEvent (SPICE_CHANNEL_CLOSED) and queue a stale
        // invokeMethod call against this object during teardown.
        if (m_mainChannel) {
            g_signal_handlers_disconnect_by_data(SPICE_CHANNEL(m_mainChannel), this);
        }
        if (m_displayChannel) {
            g_signal_handlers_disconnect_by_data(SPICE_CHANNEL(m_displayChannel), this);
        }
        if (m_cursorChannel) {
            g_signal_handlers_disconnect_by_data(SPICE_CHANNEL(m_cursorChannel), this);
        }

        disconnectSession();
        spice_session_disconnect(m_spiceSession);
        g_object_unref(m_spiceSession);
        m_spiceSession = nullptr;
    }

    m_mainChannel = nullptr;
    m_displayChannel = nullptr;
    m_cursorChannel = nullptr;
    m_inputsChannel = nullptr;
    m_playbackChannel = nullptr;

    setStatus(Disconnected);
    Q_EMIT disconnected();
}

QSize SpiceConnection::framebufferSize() const
{
    return m_frame.size();
}

void SpiceConnection::withFramebuffer(const std::function<void(const QImage &)> &use)
{
    if (!m_frame.isNull() && m_displayMarked) {
        use(m_frame);
    }
}

bool SpiceConnection::supportsScaling() const
{
    return true;
}

bool SpiceConnection::supportsLocalCursor() const
{
    return true;
}

bool SpiceConnection::supportsViewOnly() const
{
    return true;
}

bool SpiceConnection::supportsClipboardSharing() const
{
    return true;
}

SpiceHostSettings *SpiceConnection::hostSettings()
{
    return m_hostSettings.get();
}

bool SpiceConnection::hasFixedSize() const
{
    return m_fixedSize.isValid();
}

void SpiceConnection::requestSize(const QSize &size)
{
    // Not before the first frame, and not while the settings fix the size
    if (hasFixedSize() || m_frame.isNull() || size.isEmpty() || !m_mainChannel || isQuitting() || size == m_lastSentPhysicalSize) {
        return;
    }

    m_pendingResize = size;
    if (m_firstMonitorConfig) {
        // Send immediately on the first config — no debounce — so the
        // server resizes before the user sees the old framebuffer size.
        QMetaObject::invokeMethod(this, &SpiceConnection::sendMonitorConfig, Qt::QueuedConnection);
    } else {
        m_resizeTimer->start();
    }
}

void SpiceConnection::updateConfiguration()
{
    RemoteConnection::updateConfiguration();

    if (isQuitting() || m_frame.isNull()) {
        return;
    }

    applyResolutionSetting();
    if (hasFixedSize() && m_fixedSize != m_lastSentPhysicalSize) {
        m_resizeTimer->stop();
        m_pendingResize = m_fixedSize;
        sendMonitorConfig();
    }
}

// ---------------------------------------------------------------------------
// Input handling
// ---------------------------------------------------------------------------

static gint toSpiceButton(Qt::MouseButton button)
{
    switch (button) {
    case Qt::LeftButton:
        return SPICE_MOUSE_BUTTON_LEFT;
    case Qt::MiddleButton:
        return SPICE_MOUSE_BUTTON_MIDDLE;
    case Qt::RightButton:
        return SPICE_MOUSE_BUTTON_RIGHT;
    default:
        return SPICE_MOUSE_BUTTON_INVALID;
    }
}

// Map Qt::MouseButtons to the SPICE button mask bitmask
gint SpiceConnection::qtButtonsToSpiceMask(Qt::MouseButtons buttons)
{
    gint mask = 0;
    if (buttons & Qt::LeftButton) {
        mask |= SPICE_MOUSE_BUTTON_MASK_LEFT;
    }
    if (buttons & Qt::MiddleButton) {
        mask |= SPICE_MOUSE_BUTTON_MASK_MIDDLE;
    }
    if (buttons & Qt::RightButton) {
        mask |= SPICE_MOUSE_BUTTON_MASK_RIGHT;
    }
    return mask;
}

void SpiceConnection::handleKeyEvent(QKeyEvent *event)
{
    if (viewOnly() || !m_inputsChannel) {
        return;
    }

    const quint32 evdevScancode = event->nativeScanCode() - x11WaylandEvdevOffset;

    if (evdevScancode >= evdevToXtKbdMap.size()) {
        qCWarning(KRDC) << "Scancode out of range:" << evdevScancode;
        return;
    }

    guint xtScancode = evdevToXtKbdMap[evdevScancode];
    if (xtScancode == 0) {
        qCWarning(KRDC) << "Unknown mapping for evdev scancode:" << evdevScancode;
        return;
    }

    if (event->type() == QEvent::KeyPress) {
        spice_inputs_channel_key_press(m_inputsChannel, xtScancode);
    } else {
        spice_inputs_channel_key_release(m_inputsChannel, xtScancode);
    }
}

void SpiceConnection::sendWheelEvent(QWheelEvent *event)
{
    if (viewOnly() || !m_inputsChannel) {
        return;
    }

    const QPoint delta = event->angleDelta();

    if (delta.y() > 0) {
        spice_inputs_channel_button_press(m_inputsChannel, SPICE_MOUSE_BUTTON_UP, m_buttonMask);
        spice_inputs_channel_button_release(m_inputsChannel, SPICE_MOUSE_BUTTON_UP, m_buttonMask);
    } else if (delta.y() < 0) {
        spice_inputs_channel_button_press(m_inputsChannel, SPICE_MOUSE_BUTTON_DOWN, m_buttonMask);
        spice_inputs_channel_button_release(m_inputsChannel, SPICE_MOUSE_BUTTON_DOWN, m_buttonMask);
    }
}

void SpiceConnection::sendMouseEvent(QMouseEvent *event)
{
    if (viewOnly() || !m_inputsChannel) {
        return;
    }

    const QPoint position = event->position().toPoint();
    m_buttonMask = qtButtonsToSpiceMask(event->buttons());

    if (m_serverMouseMode) {
        // Server-side mouse: send relative delta from last position.
        if (!m_lastMousePos.isNull()) {
            const QPoint delta = position - m_lastMousePos;
            if (!delta.isNull()) {
                spice_inputs_channel_motion(m_inputsChannel, delta.x(), delta.y(), m_buttonMask);
            }
        }
        m_lastMousePos = position;
    } else {
        // Client-side mouse: send absolute position.
        spice_inputs_channel_position(m_inputsChannel, position.x(), position.y(), 0 /* display id */, m_buttonMask);
    }

    // Also send explicit press/release for button state changes
    const gint button = toSpiceButton(event->button());
    if (button != SPICE_MOUSE_BUTTON_INVALID) {
        if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick) {
            spice_inputs_channel_button_press(m_inputsChannel, button, m_buttonMask);
        } else if (event->type() == QEvent::MouseButtonRelease) {
            spice_inputs_channel_button_release(m_inputsChannel, button, m_buttonMask);
        }
    }
}

// ---------------------------------------------------------------------------
// Session signal wiring
// ---------------------------------------------------------------------------

namespace
{

struct SignalBinding {
    const char *name;
    GCallback callback;
};

void connectSignals(gpointer instance, gpointer userData, std::initializer_list<SignalBinding> bindings)
{
    for (const auto &binding : bindings) {
        g_signal_connect(instance, binding.name, binding.callback, userData);
    }
}

} // namespace

void SpiceConnection::connectSession()
{
    connectSignals(m_spiceSession,
                   this,
                   {
                       {"channel-new", G_CALLBACK(cbChannelNew)},
                       {"channel-destroy", G_CALLBACK(cbChannelDestroy)},
                   });
}

void SpiceConnection::disconnectSession()
{
    m_guestClipboard.setChannel(nullptr);
    g_signal_handlers_disconnect_by_data(m_spiceSession, this);
}

// ---------------------------------------------------------------------------
// Static GLib callbacks – dispatch to SpiceConnection methods via QMetaObject::invokeMethod
// ---------------------------------------------------------------------------

void SpiceConnection::cbChannelNew(SpiceSession * /*session*/, SpiceChannel *channel, gpointer data)
{
    Q_ASSERT(channel != nullptr);
    Q_ASSERT(data != nullptr);

    auto *self = static_cast<SpiceConnection *>(data);
    bool shouldConnect = true;

    if (SPICE_IS_MAIN_CHANNEL(channel)) {
        self->m_mainChannel = SPICE_MAIN_CHANNEL(channel);
        connectSignals(channel,
                       self,
                       {
                           {"channel-event", G_CALLBACK(cbChannelEvent)},
                           // main-agent-update fires when the guest agent connects or disconnects.
                           // Use it to send a pending monitor config once the agent is available.
                           {"main-agent-update", G_CALLBACK(cbMainAgentUpdate)},
                           {"main-mouse-update", G_CALLBACK(cbMainMouseUpdate)},
                       });
        self->m_guestClipboard.setChannel(self->m_mainChannel);
        // The main channel is connected by spice_session_connect(); don't call
        // spice_channel_connect() on it — that would start a duplicate connection.
        shouldConnect = false;

    } else if (SPICE_IS_DISPLAY_CHANNEL(channel)) {
        self->m_displayChannel = SPICE_DISPLAY_CHANNEL(channel);
        connectSignals(channel,
                       self,
                       {
                           {"channel-event", G_CALLBACK(cbDisplayChannelEvent)},
                           {"display-primary-create", G_CALLBACK(cbDisplayPrimary)},
                           {"display-primary-destroy", G_CALLBACK(cbDisplayPrimaryDestroy)},
                           {"display-invalidate", G_CALLBACK(cbDisplayInvalidate)},
                           {"display-mark", G_CALLBACK(cbDisplayMark)},
                       });

    } else if (SPICE_IS_CURSOR_CHANNEL(channel)) {
        self->m_cursorChannel = SPICE_CURSOR_CHANNEL(channel);
        connectSignals(channel,
                       self,
                       {
                           {"cursor-set", G_CALLBACK(cbCursorSet)},
                           {"cursor-hide", G_CALLBACK(cbCursorHide)},
                           {"cursor-reset", G_CALLBACK(cbCursorReset)},
                       });

    } else if (SPICE_IS_INPUTS_CHANNEL(channel)) {
        self->m_inputsChannel = SPICE_INPUTS_CHANNEL(channel);

    } else if (SPICE_IS_PLAYBACK_CHANNEL(channel)) {
        self->m_playbackChannel = SPICE_PLAYBACK_CHANNEL(channel);
        // SpiceAudio connects the audio channels after installing its handlers. It leaves out a channel
        // that is already connected, so connecting an unwanted one here keeps it from playing or recording.
        shouldConnect = !self->m_enableAudio;

    } else if (SPICE_IS_RECORD_CHANNEL(channel)) {
        shouldConnect = !self->m_enableMicrophone;
    }

    // spice_session_connect() handles the main channel and SpiceAudio the wanted
    // audio channels. All other channels must be connected explicitly here.
    if (shouldConnect) {
        spice_channel_connect(channel);
    }
}

void SpiceConnection::cbChannelDestroy(SpiceSession * /*session*/, SpiceChannel *channel, gpointer data)
{
    Q_ASSERT(channel != nullptr);
    Q_ASSERT(data != nullptr);

    auto *self = static_cast<SpiceConnection *>(data);

    // Disconnect any per-channel signals we connected in cbChannelNew
    g_signal_handlers_disconnect_by_data(channel, self);

    if (SPICE_IS_MAIN_CHANNEL(channel) && SPICE_MAIN_CHANNEL(channel) == self->m_mainChannel) {
        self->m_guestClipboard.setChannel(nullptr);
        self->m_mainChannel = nullptr;
    } else if (SPICE_IS_DISPLAY_CHANNEL(channel) && SPICE_DISPLAY_CHANNEL(channel) == self->m_displayChannel) {
        self->m_displayChannel = nullptr;
    } else if (SPICE_IS_CURSOR_CHANNEL(channel) && SPICE_CURSOR_CHANNEL(channel) == self->m_cursorChannel) {
        self->m_cursorChannel = nullptr;
    } else if (SPICE_IS_INPUTS_CHANNEL(channel) && SPICE_INPUTS_CHANNEL(channel) == self->m_inputsChannel) {
        self->m_inputsChannel = nullptr;
    } else if (SPICE_IS_PLAYBACK_CHANNEL(channel) && SPICE_PLAYBACK_CHANNEL(channel) == self->m_playbackChannel) {
        self->m_playbackChannel = nullptr;
    }
}

void SpiceConnection::cbChannelEvent(SpiceChannel *channel, SpiceChannelEvent event, gpointer data)
{
    auto *self = static_cast<SpiceConnection *>(data);

    if (self->isQuitting()) {
        return;
    }

    switch (event) {
    case SPICE_CHANNEL_OPENED:
        QMetaObject::invokeMethod(self, &SpiceConnection::onChannelConnected, Qt::QueuedConnection);
        break;
    case SPICE_CHANNEL_CLOSED:
        QMetaObject::invokeMethod(self, &SpiceConnection::onChannelDisconnected, Qt::QueuedConnection);
        break;
    case SPICE_CHANNEL_ERROR_CONNECT:
    case SPICE_CHANNEL_ERROR_TLS:
    case SPICE_CHANNEL_ERROR_LINK:
    case SPICE_CHANNEL_ERROR_IO: {
        const GError *error = spice_channel_get_error(channel);
        const QString details = error ? QString::fromUtf8(error->message) : QString();
        const int ioErrorCode = error && error->domain == G_IO_ERROR ? error->code : -1;
        const bool nameNotFound = error && error->domain == G_RESOLVER_ERROR;
        QMetaObject::invokeMethod(
            self,
            [self, event, ioErrorCode, nameNotFound, details]() {
                self->onChannelError(event, ioErrorCode, nameNotFound, details);
            },
            Qt::QueuedConnection);
        break;
    }
    case SPICE_CHANNEL_ERROR_AUTH:
        // channel-event fires on the GUI thread (Qt uses QEventDispatcherGlib,
        // so the GLib default context IS the Qt event loop). We must not block
        // here — use QueuedConnection to defer the dialog to the next iteration.
        QMetaObject::invokeMethod(self, &SpiceConnection::requestPassword, Qt::QueuedConnection);
        break;
    default:
        break;
    }
}

void SpiceConnection::cbDisplayChannelEvent(SpiceChannel *channel, SpiceChannelEvent event, gpointer data)
{
    auto *self = static_cast<SpiceConnection *>(data);
    if (self->isQuitting()) {
        return;
    }

    if (event != SPICE_CHANNEL_OPENED) {
        return;
    }

    // The display channel just finished its handshake. If the server already
    // pushed a primary surface (possible on fast connections) we may have missed
    // the display-primary-create signal. Query it now as a fallback.
    SpiceDisplayPrimary primary;
    if (spice_display_channel_get_primary(channel, 0, &primary)) {
        cbDisplayPrimary(channel, static_cast<gint>(primary.format), primary.width, primary.height, primary.stride, primary.shmid, primary.data, self);
        if (primary.marked) {
            cbDisplayMark(channel, TRUE, self);
        }
    }
}

// Helper: map SpiceSurfaceFmt to QImage::Format. Returns Format_Invalid on unknown formats.
static QImage::Format spiceFmtToQt(gint format)
{
    switch (static_cast<SpiceSurfaceFmt>(format)) {
    case SPICE_SURFACE_FMT_32_xRGB:
        return QImage::Format_RGB32;
    case SPICE_SURFACE_FMT_32_ARGB:
        return QImage::Format_ARGB32;
    default:
        return QImage::Format_Invalid;
    }
}

void SpiceConnection::cbDisplayPrimary(SpiceChannel * /*channel*/,
                                       gint format,
                                       gint width,
                                       gint height,
                                       gint stride,
                                       gint /*shmid*/,
                                       gpointer pixels,
                                       gpointer data)
{
    auto *self = static_cast<SpiceConnection *>(data);
    if (self->isQuitting()) {
        return;
    }

    const QImage::Format qFormat = spiceFmtToQt(format);
    if (qFormat == QImage::Format_Invalid) {
        qCWarning(KRDC) << "SPICE: unsupported surface format" << format;
        return;
    }

    QImage frame(static_cast<const uchar *>(pixels), width, height, stride, qFormat);
    QMetaObject::invokeMethod(
        self,
        [self, frame = frame.copy()]() {
            self->onDisplayPrimary(frame);
        },
        Qt::QueuedConnection);
}

void SpiceConnection::cbDisplayPrimaryDestroy(SpiceChannel * /*channel*/, gpointer data)
{
    auto *self = static_cast<SpiceConnection *>(data);
    if (self->isQuitting()) {
        return;
    }

    QMetaObject::invokeMethod(
        self,
        [self]() {
            self->m_displayMarked = false;
            const QRect frameRect = self->m_frame.rect();
            self->m_frame = QImage();
            Q_EMIT self->framebufferUpdated(frameRect);
        },
        Qt::QueuedConnection);
}

void SpiceConnection::cbDisplayInvalidate(SpiceChannel *channel, gint x, gint y, gint w, gint h, gpointer data)
{
    auto *self = static_cast<SpiceConnection *>(data);
    if (self->isQuitting()) {
        return;
    }

    SpiceDisplayPrimary primary;
    if (!spice_display_channel_get_primary(channel, 0, &primary)) {
        return;
    }

    const QImage::Format qFormat = spiceFmtToQt(static_cast<gint>(primary.format));
    if (qFormat == QImage::Format_Invalid) {
        return;
    }

    // Wrap the live SPICE buffer in a QImage view and deep-copy only the dirty
    // rect. The callback is on the GUI thread so the buffer is valid right now.
    const QImage src(primary.data, primary.width, primary.height, primary.stride, qFormat);
    QImage patch = src.copy(x, y, w, h);

    QMetaObject::invokeMethod(
        self,
        [self, x, y, patch = std::move(patch)]() {
            self->onDisplayInvalidate(x, y, patch);
        },
        Qt::QueuedConnection);
}

void SpiceConnection::cbDisplayMark(SpiceChannel * /*channel*/, gboolean mark, gpointer data)
{
    auto *self = static_cast<SpiceConnection *>(data);
    if (self->isQuitting()) {
        return;
    }

    QMetaObject::invokeMethod(
        self,
        [self, mark]() {
            self->onDisplayMark(mark);
        },
        Qt::QueuedConnection);
}

void SpiceConnection::cbMainAgentUpdate(SpiceChannel *channel, gpointer data)
{
    auto *self = static_cast<SpiceConnection *>(data);
    if (self->isQuitting()) {
        return;
    }

    // If the agent just became available and we have a pending resize, send it now.
    if (spice_main_channel_agent_test_capability(SPICE_MAIN_CHANNEL(channel), VD_AGENT_CAP_MONITORS_CONFIG)) {
        if (self->m_pendingResize.isValid()) {
            QMetaObject::invokeMethod(self, &SpiceConnection::sendMonitorConfig, Qt::QueuedConnection);
        }
    }
}

void SpiceConnection::cbMainMouseUpdate(SpiceChannel *channel, gpointer data)
{
    auto *self = static_cast<SpiceConnection *>(data);
    if (self->isQuitting()) {
        return;
    }

    gint mode = 0;
    g_object_get(channel, "mouse-mode", &mode, nullptr);
    const bool serverMode = (mode == SPICE_MOUSE_MODE_SERVER);
    QMetaObject::invokeMethod(
        self,
        [self, serverMode]() {
            self->onMouseModeUpdate(serverMode);
        },
        Qt::QueuedConnection);
}

// ---------------------------------------------------------------------------
// Cursor channel callbacks
// ---------------------------------------------------------------------------

// Queued, so that it stays in order with new cursors
void SpiceConnection::resetCursor(SpiceConnection *self)
{
    QMetaObject::invokeMethod(
        self,
        [self]() {
            Q_EMIT self->cursorChanged(QCursor());
        },
        Qt::QueuedConnection);
}

void SpiceConnection::cbCursorSet(SpiceCursorChannel * /*channel*/, gint width, gint height, gint hot_x, gint hot_y, gpointer rgba, gpointer data)
{
    auto *self = static_cast<SpiceConnection *>(data);
    if (self->isQuitting()) {
        return;
    }

    // Only ALPHA cursors carry 32-bit ARGB pre-multiplied data.
    // Other types (MONO, COLOR*) are uncommon on modern SPICE servers.
    // We build a QCursor from the ARGB data; for unsupported types fall back
    // to the default arrow cursor.
    if (!rgba || width <= 0 || height <= 0) {
        resetCursor(self);
        return;
    }

    // The SPICE server delivers ALPHA cursors as ARGB32 pre-multiplied.
    const QImage img(static_cast<const uchar *>(rgba), width, height, width * 4, QImage::Format_ARGB32_Premultiplied);

    QCursor cursor(QPixmap::fromImage(img.copy()), hot_x, hot_y);
    QMetaObject::invokeMethod(
        self,
        [self, cursor]() {
            Q_EMIT self->cursorChanged(cursor);
        },
        Qt::QueuedConnection);
}

void SpiceConnection::cbCursorHide(SpiceCursorChannel * /*channel*/, gpointer data)
{
    auto *self = static_cast<SpiceConnection *>(data);
    if (self->isQuitting()) {
        return;
    }
    resetCursor(self);
}

void SpiceConnection::cbCursorReset(SpiceCursorChannel * /*channel*/, gpointer data)
{
    // reset = hide the custom cursor and restore the default
    auto *self = static_cast<SpiceConnection *>(data);
    if (self->isQuitting()) {
        return;
    }
    resetCursor(self);
}

// ---------------------------------------------------------------------------
// Queued handlers (GUI thread)
// ---------------------------------------------------------------------------

void SpiceConnection::applyPasswordAndConnect(const QString &password)
{
    g_object_set(m_spiceSession, "password", password.toUtf8().constData(), nullptr);
    spice_session_connect(m_spiceSession);
}

void SpiceConnection::requestPassword()
{
    if (isQuitting()) {
        return;
    }
    m_passwordToSave.clear();
    setStatus(Authenticating);

    // If the wallet credential was used on the previous attempt and the server
    // rejected it, the stored password is stale — remove it now so it won't be
    // silently retried on a future reconnect.
    if (m_walletPasswordUsed) {
        m_walletPasswordUsed = false;
        deleteWalletPassword();
    }

    // First attempt: try wallet / URL credentials silently before showing UI.
    if (m_firstPasswordTry) {
        m_firstPasswordTry = false;

        readWalletPassword([this](const QString &walletPassword) {
            m_walletPasswordUsed = !walletPassword.isEmpty();
            const QString silentPw = m_walletPasswordUsed ? walletPassword : m_url.password();
            if (silentPw.isEmpty()) {
                askForPassword();
            } else {
                applyPasswordAndConnect(silentPw);
            }
        });
        return;
    }
    askForPassword();
}

void SpiceConnection::askForPassword()
{
    LoginRequest request;
    request.canSavePassword = !m_fileConnection;
    if (m_fileConnection && !m_fileConnection->password.isEmpty()) {
        request.prompt =
            i18nc("@info", "The server rejected the password in the connection file, which may have expired. Open a new file, or enter the password.");
    } else {
        request.prompt = i18n("Authentication is required to connect to <b>%1</b>.", m_url.host());
    }

    requestLogin(request, [this](const Login &login, bool savePassword) {
        if (savePassword) {
            m_passwordToSave = login.password;
        }
        applyPasswordAndConnect(login.password);
    });
}

void SpiceConnection::onChannelConnected()
{
    // The main channel opened — we are authenticated and ready.
    if (!m_passwordToSave.isEmpty()) {
        const QString password = m_passwordToSave;
        m_passwordToSave.clear();
        saveWalletPassword(password);
    }
    if (status() != Connected) {
        setStatus(Connected);
    }
}

void SpiceConnection::onChannelDisconnected()
{
    m_passwordToSave.clear();
    if (!isQuitting()) {
        setStatus(Disconnected);
        Q_EMIT disconnected();
    }
}

static ConnectionError::NetworkFailure networkFailure(int ioErrorCode)
{
    switch (ioErrorCode) {
    case G_IO_ERROR_CONNECTION_REFUSED:
        return ConnectionError::NetworkFailure::Refused;
    case G_IO_ERROR_TIMED_OUT:
        return ConnectionError::NetworkFailure::NoResponse;
    case G_IO_ERROR_HOST_UNREACHABLE:
    case G_IO_ERROR_NETWORK_UNREACHABLE:
        return ConnectionError::NetworkFailure::Unreachable;
    default:
        return ConnectionError::NetworkFailure::Unknown;
    }
}

void SpiceConnection::onChannelError(int event, int ioErrorCode, bool nameNotFound, const QString &details)
{
    if (isQuitting()) {
        return;
    }

    ConnectionError error;
    if (status() == Connected) {
        error = ConnectionError::create(ConnectionError::Stage::ConnectionLost, QString(), details);
    } else {
        switch (static_cast<SpiceChannelEvent>(event)) {
        case SPICE_CHANNEL_ERROR_TLS:
            error = ConnectionError::create(ConnectionError::Stage::Security, i18nc("@label", "The TLS handshake failed."), details);
            error.steps.prepend(i18nc("@info", "Check whether the server accepts TLS only on a separate port, and that its certificate is trusted."));
            break;
        case SPICE_CHANNEL_ERROR_LINK:
            error = ConnectionError::create(ConnectionError::Stage::Session, i18nc("@label", "The server rejected the SPICE connection."), details);
            error.steps.prepend(i18nc("@info", "Check that this port belongs to a SPICE server with a compatible protocol version."));
            break;
        default:
            if (nameNotFound) {
                error = ConnectionError::create(ConnectionError::Stage::NameResolution, i18nc("@label", "No IP address was found for this name."), details);
                break;
            }
            const ConnectionError::NetworkFailure failure = networkFailure(ioErrorCode);
            error = ConnectionError::networkFailure(failure, details);
            if (failure != ConnectionError::NetworkFailure::Unreachable) {
                error.steps << i18nc("@info", "Make sure the virtual machine is running, and its SPICE display listens on this address.");
            }
            break;
        }
    }
    reportError(error);

    setStatus(Disconnected);
    Q_EMIT disconnected();
}

void SpiceConnection::onDisplayPrimary(QImage frame)
{
    const bool sizeChanged = (frame.size() != m_frame.size());
    m_frame = std::move(frame);
    if (sizeChanged) {
        Q_EMIT framebufferResized();
    }
    Q_EMIT framebufferUpdated(m_frame.rect());
}

void SpiceConnection::onDisplayInvalidate(int x, int y, QImage patch)
{
    if (m_frame.isNull()) {
        return;
    }
    QPainter painter(&m_frame);
    painter.drawImage(QPoint(x, y), patch);
    Q_EMIT framebufferUpdated(QRect(QPoint(x, y), patch.size()));
}

void SpiceConnection::onDisplayMark(bool mark)
{
    m_displayMarked = mark;
    if (mark) {
        Q_EMIT framebufferUpdated(m_frame.rect());
    }
}

void SpiceConnection::sendMonitorConfig()
{
    if (!m_mainChannel || !m_pendingResize.isValid() || isQuitting()) {
        return;
    }

    if (!spice_main_channel_agent_test_capability(m_mainChannel, VD_AGENT_CAP_MONITORS_CONFIG)) {
        qCWarning(KRDC) << "SPICE: guest agent does not support monitor config"
                           " — is spice-vdagent running in the guest?";
        return;
    }

    const int w = m_pendingResize.width();
    const int h = m_pendingResize.height();
    qCDebug(KRDC) << "SPICE: sending monitor config" << w << "x" << h;
    // Ensure the display is marked enabled, then update its resolution.
    // update=TRUE on update_display sends the config immediately; we also
    // call send_monitor_config explicitly for older agent versions.
    spice_main_channel_update_display_enabled(m_mainChannel, 0, TRUE, FALSE);
    spice_main_channel_update_display(m_mainChannel, 0, 0, 0, w, h, FALSE);
    spice_main_channel_send_monitor_config(m_mainChannel);
    m_lastSentPhysicalSize = QSize(w, h);
    m_pendingResize = QSize(); // clear so agent-update won't re-fire this
    m_firstMonitorConfig = false; // subsequent resizes use the debounce timer
}

void SpiceConnection::onMouseModeUpdate(bool serverMode)
{
    if (m_serverMouseMode == serverMode) {
        return;
    }
    m_serverMouseMode = serverMode;
    m_lastMousePos = QPoint(); // reset so next event doesn't send a huge delta
    qCDebug(KRDC) << "SPICE: mouse mode changed to" << (serverMode ? "server (relative)" : "client (absolute)");
    if (serverMode) {
        // Try to switch back to client mode — most desktops accept this.
        // If the server refuses, m_serverMouseMode stays true and we stay in
        // relative-motion mode.
        spice_main_channel_request_mouse_mode(m_mainChannel, SPICE_MOUSE_MODE_CLIENT);
    }
}

void SpiceConnection::handleLocalClipboardChanged(const QMimeData *data)
{
    m_guestClipboard.offer(data);
}
