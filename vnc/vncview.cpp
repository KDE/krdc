/*
    SPDX-FileCopyrightText: 2007-2013 Urs Wolfer <uwolfer@kde.org>
    SPDX-FileCopyrightText: 2021 Rafał Lalik <rafallalik@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "vncview.h"
#include "vncconnection.h"

#include <KActionCollection>
#include <KMainWindow>
#include <KXMLGUIClient>

#include <QAction>

VncView::VncView(VncConnection *connection, QWidget *parent)
    : RemoteView(connection, parent)
    , m_vncConnection(connection)
{
    // Once, when connecting starts: the Connecting status can be reported again later
    connect(connection, &RemoteConnection::statusChanged, this, &VncView::applyQualityPreset, Qt::SingleShotConnection);
    connect(connection, &RemoteConnection::statusChanged, this, [this](RemoteConnection::RemoteStatus status) {
        if (status == RemoteConnection::Connected) {
            prepareForFrames();
        }
    });
    connect(connection, &VncConnection::localCursorNeeded, this, [this] {
        setCursor(localDefaultCursor());
        m_forceLocalCursor = true;
    });

    // Wait until the user stops dragging
    m_desktopResizeTimer.setSingleShot(true);
    m_desktopResizeTimer.setInterval(500);
    connect(&m_desktopResizeTimer, &QTimer::timeout, this, &VncView::requestDesktopSize);
    connect(connection, &VncConnection::desktopResizable, this, &VncView::requestDesktopSize);
    connect(connection, &RemoteConnection::viewOnlyChanged, this, &VncView::requestDesktopSize);
}

void VncView::applyQualityPreset()
{
    // set local cursor on by default because low quality mostly means slow internet connection
    if (m_vncConnection->hostSettings()->qualityPreset() == VncQualityPreset::Low) {
        showLocalCursor(RemoteView::CursorOn);
        // KRDC does always just have one main window, so at(0) is safe
        KXMLGUIClient *mainWindow = dynamic_cast<KXMLGUIClient *>(KMainWindow::memberList().at(0));
        if (mainWindow) {
            mainWindow->actionCollection()->action(QLatin1String("show_local_cursor"))->setChecked(true);
        }
    }
}

void VncView::prepareForFrames()
{
    setAttribute(Qt::WA_OpaquePaintEvent);

    if (!m_hasRemoteCursor) {
        setCursor(((localCursorState() == CursorOn) || m_forceLocalCursor) ? localDefaultCursor() : Qt::BlankCursor);
    }

    setFocusPolicy(Qt::WheelFocus);
}

QSize VncView::sizeHint() const
{
    return size();
}

QSize VncView::minimumSizeHint() const
{
    return size();
}

void VncView::updateConfiguration()
{
    RemoteView::updateConfiguration();
    requestDesktopSize();

    if (!parentWidget()) {
        return;
    }

    if (m_vncConnection->status() == RemoteConnection::Connected && !window()->isFullScreen()) {
        const bool wantScale = m_vncConnection->hostSettings()->windowedScale();
        if (wantScale != scaling()) {
            enableScaling(wantScale);
            return;
        }
    }

    // Update the scaling mode in case KeepAspectRatio changed
    scaleResize(parentWidget()->width(), parentWidget()->height());
}

void VncView::scaleResize(int w, int h)
{
    RemoteView::scaleResize(w, h);
    m_desktopResizeTimer.start();
}

void VncView::showEvent(QShowEvent *event)
{
    RemoteView::showEvent(event);
    m_desktopResizeTimer.start();
}

void VncView::handleDevicePixelRatioChange()
{
    m_desktopResizeTimer.start();
    RemoteView::handleDevicePixelRatioChange();
}

bool VncView::windowFollowsFramebuffer() const
{
    // The window and the desktop must not both follow each other
    return !m_vncConnection->resizesDesktop();
}

void VncView::requestDesktopSize()
{
    // A tab gets its size when it is shown
    if (isVisible()) {
        m_vncConnection->requestDesktopSize(sizeWithoutScrollBars() * devicePixelRatioF());
    }
}

void VncView::showLocalCursor(LocalCursorState state)
{
    RemoteView::showLocalCursor(state);
    m_hasRemoteCursor = false;

    if (state == CursorOn) {
        // show local cursor, hide remote one
        setCursor(localDefaultCursor());
    } else {
        // hide local cursor, show remote one
        setCursor(Qt::BlankCursor);
    }
    m_vncConnection->setShowLocalCursor(state == CursorOn);
}

void VncView::setRemoteCursor(const QCursor &cursor)
{
    m_hasRemoteCursor = true;
    setCursor(cursor);
}
