/*
    SPDX-License-Identifier: LGPL-2.1-only OR LGPL-3.0-only OR LicenseRef-KDE-Accepted-LGPL
    SPDX-FileCopyrightText: 2020 David Redondo <kde@david-redondo.de>
*/

#include "waylandinhibition_p.h"

#include <QDebug>
#include <QGuiApplication>
#include <QSharedPointer>
#include <QWaylandClientExtensionTemplate>
#include <QtWaylandClientVersion>
#include <qpa/qplatformnativeinterface.h>

#include "qwayland-keyboard-shortcuts-inhibit-unstable-v1.h"

class ShortcutsInhibitor : public QtWayland::zwp_keyboard_shortcuts_inhibitor_v1
{
public:
    explicit ShortcutsInhibitor(::zwp_keyboard_shortcuts_inhibitor_v1 *id)
        : QtWayland::zwp_keyboard_shortcuts_inhibitor_v1(id)
    {
    }

    ~ShortcutsInhibitor() override
    {
        destroy();
    }
    Q_DISABLE_COPY_MOVE(ShortcutsInhibitor)

    void zwp_keyboard_shortcuts_inhibitor_v1_active() override
    {
        m_active = true;
    }

    void zwp_keyboard_shortcuts_inhibitor_v1_inactive() override
    {
        m_active = false;
    }

    bool isActive() const
    {
        return m_active;
    }

private:
    bool m_active = false;
};

class ShortcutsInhibitManager : public QWaylandClientExtensionTemplate<ShortcutsInhibitManager>, public QtWayland::zwp_keyboard_shortcuts_inhibit_manager_v1
{
    Q_OBJECT

public:
    ShortcutsInhibitManager()
        : QWaylandClientExtensionTemplate<ShortcutsInhibitManager>(1)
    {
        initialize();
    }
    ~ShortcutsInhibitManager() override
    {
        if (isInitialized()) {
            destroy();
        }
    }

    // A surface can only have one inhibitor, so the views of a window share it.
    // Returns false if it could not be created.
    bool startInhibition(QWindow *window)
    {
        if (auto it = m_inhibitions.find(window); it != m_inhibitions.end()) {
            ++it->users;
            return true;
        }
        if (!isInitialized()) {
            return false;
        }
        QPlatformNativeInterface *nativeInterface = qGuiApp->platformNativeInterface();
        if (!nativeInterface) {
            return false;
        }
        auto seat = static_cast<wl_seat *>(nativeInterface->nativeResourceForIntegration("wl_seat"));
        auto surface = static_cast<wl_surface *>(nativeInterface->nativeResourceForWindow("surface", window));
        if (!seat || !surface) {
            return false;
        }
        m_inhibitions.insert(window, {QSharedPointer<ShortcutsInhibitor>(new ShortcutsInhibitor(inhibit_shortcuts(surface, seat))), 1});
        return true;
    }

    void stopInhibition(QWindow *window)
    {
        if (auto it = m_inhibitions.find(window); it != m_inhibitions.end() && --it->users <= 0) {
            m_inhibitions.erase(it);
        }
    }

    struct Inhibition {
        QSharedPointer<ShortcutsInhibitor> inhibitor;
        int users = 0;
    };
    QHash<QWindow *, Inhibition> m_inhibitions;
};

static std::shared_ptr<ShortcutsInhibitManager> theManager()
{
    static std::weak_ptr<ShortcutsInhibitManager> managerInstance;
    std::shared_ptr<ShortcutsInhibitManager> ret = managerInstance.lock();
    if (!ret) {
        ret = std::make_shared<ShortcutsInhibitManager>();
        managerInstance = ret;
    }
    return ret;
}

WaylandInhibition::WaylandInhibition(QWidget *widget)
    : ShortcutInhibition()
    , m_widget(widget)
    , m_manager(theManager())
{
}

WaylandInhibition::~WaylandInhibition()
{
    WaylandInhibition::disableInhibition();
}

bool WaylandInhibition::shortcutsAreInhibited() const
{
    return m_window != nullptr;
}

void WaylandInhibition::enableInhibition()
{
    if (m_window) {
        return;
    }
    QWindow *window = m_widget->window()->windowHandle();
    if (window && m_manager->startInhibition(window)) {
        m_window = window;
    }
}

void WaylandInhibition::disableInhibition()
{
    if (m_window) {
        m_manager->stopInhibition(m_window);
        m_window = nullptr;
    }
}

#include "waylandinhibition.moc"
