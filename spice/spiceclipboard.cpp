/*
    SPDX-FileCopyrightText: 2024 KRDC Contributors

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "spiceclipboard.h"
#include "hostsettings.h"
#include "remoteconnection.h"

#include <QBuffer>
#include <QClipboard>
#include <QGuiApplication>
#include <QImage>
#include <QMimeData>

#include <algorithm>
#include <memory>

#include <spice/vd_agent.h>

SpiceClipboard::SpiceClipboard(RemoteConnection *connection)
    : m_connection(connection)
{
}

SpiceClipboard::~SpiceClipboard()
{
    setChannel(nullptr);
}

void SpiceClipboard::setChannel(SpiceMainChannel *channel)
{
    if (m_channel) {
        g_signal_handlers_disconnect_by_data(m_channel, this);
    }
    m_channel = channel;
    if (m_channel) {
        // The guest's release signal is ignored: the local clipboard keeps its content.
        g_signal_connect(m_channel, "main-clipboard-selection-grab", G_CALLBACK(cbGrab), this);
        g_signal_connect(m_channel, "main-clipboard-selection-request", G_CALLBACK(cbRequest), this);
        g_signal_connect(m_channel, "main-clipboard-selection", G_CALLBACK(cbData), this);
    }
}

bool SpiceClipboard::exchangeAllowed() const
{
    return m_connection->hostSettings()->clipboardSharing() && !m_connection->viewOnly();
}

// RemoteConnection only passes on local content while the exchange is allowed.
void SpiceClipboard::offer(const QMimeData *data)
{
    if (!m_channel || !spice_main_channel_agent_test_capability(m_channel, VD_AGENT_CAP_CLIPBOARD_BY_DEMAND)) {
        return;
    }

    QList<guint32> types;
    if (data->hasImage()) {
        types.append(VD_AGENT_CLIPBOARD_IMAGE_PNG);
    }
    if (data->hasText()) {
        types.append(VD_AGENT_CLIPBOARD_UTF8_TEXT);
    }

    if (!types.isEmpty()) {
        spice_main_channel_clipboard_selection_grab(m_channel, VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD, types.data(), static_cast<int>(types.size()));
    }
}

// The guest has new clipboard content in these types.
gboolean SpiceClipboard::cbGrab(SpiceMainChannel * /*channel*/, guint selection, guint32 *types, guint ntypes, gpointer data)
{
    if (selection != VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD) {
        return FALSE;
    }

    auto *self = static_cast<SpiceClipboard *>(data);
    QMetaObject::invokeMethod(
        self,
        [self, types = QList<guint32>(types, types + ntypes)]() {
            self->onGrab(types);
        },
        Qt::QueuedConnection);
    return TRUE;
}

static QByteArray encodeImage(const QImage &image, const char *format)
{
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    return image.save(&buffer, format) ? bytes : QByteArray();
}

// Empty if the local clipboard has nothing of this type
static QByteArray localContent(guint32 type)
{
    const QClipboard *clipboard = QGuiApplication::clipboard();
    switch (type) {
    case VD_AGENT_CLIPBOARD_UTF8_TEXT:
        return clipboard->text().toUtf8();
    case VD_AGENT_CLIPBOARD_IMAGE_PNG:
        return encodeImage(clipboard->image(), "PNG");
    case VD_AGENT_CLIPBOARD_IMAGE_BMP:
        return encodeImage(clipboard->image(), "BMP");
    default:
        return QByteArray();
    }
}

// The guest wants the local clipboard content, usually after offer().
gboolean SpiceClipboard::cbRequest(SpiceMainChannel *channel, guint selection, guint32 type, gpointer data)
{
    if (selection != VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD || !static_cast<SpiceClipboard *>(data)->exchangeAllowed()) {
        return FALSE;
    }

    const QByteArray content = localContent(type);
    if (content.isEmpty()) {
        return FALSE;
    }

    spice_main_channel_clipboard_selection_notify(channel, selection, type, reinterpret_cast<const guchar *>(content.constData()), content.size());
    return TRUE;
}

// The guest sends the content requested in onGrab().
void SpiceClipboard::cbData(SpiceMainChannel * /*channel*/, guint selection, guint32 type, guchar *content, guint size, gpointer data)
{
    if (selection != VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD || size == 0) {
        return;
    }

    auto *self = static_cast<SpiceClipboard *>(data);
    QMetaObject::invokeMethod(
        self,
        [self, type, content = QByteArray(reinterpret_cast<const char *>(content), size)]() {
            self->onData(type, content);
        },
        Qt::QueuedConnection);
}

void SpiceClipboard::onGrab(const QList<guint32> &types)
{
    if (!m_channel || !exchangeAllowed()) {
        return;
    }

    static constexpr guint32 typesByPreference[] = {VD_AGENT_CLIPBOARD_IMAGE_PNG, VD_AGENT_CLIPBOARD_UTF8_TEXT, VD_AGENT_CLIPBOARD_IMAGE_BMP};
    const auto *type = std::ranges::find_first_of(typesByPreference, types);
    if (type != std::end(typesByPreference)) {
        spice_main_channel_clipboard_selection_request(m_channel, VD_AGENT_CLIPBOARD_SELECTION_CLIPBOARD, *type);
    }
}

void SpiceClipboard::onData(guint32 type, const QByteArray &content)
{
    auto mimeData = std::make_unique<QMimeData>();
    switch (type) {
    case VD_AGENT_CLIPBOARD_UTF8_TEXT:
        mimeData->setText(QString::fromUtf8(content));
        break;
    case VD_AGENT_CLIPBOARD_IMAGE_PNG:
    case VD_AGENT_CLIPBOARD_IMAGE_BMP: {
        const QImage image = QImage::fromData(content);
        if (image.isNull()) {
            return;
        }
        mimeData->setImageData(image);
        break;
    }
    default:
        return;
    }
    m_connection->remoteClipboardChanged(mimeData.release());
}
