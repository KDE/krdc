/*
    SPDX-License-Identifier: LGPL-2.1-only OR LGPL-3.0-only OR LicenseRef-KDE-Accepted-LGPL
    SPDX-FileCopyrightText: 2020 David Redondo <kde@david-redondo.de>
*/

#ifndef WAYLANDSHORTCUTINHIBITOR_H
#define WAYLANDSHORTCUTINHIBITOR_H

#include "shortcutinhibition_p.h"

#include <QWidget>
#include <QWindow>

#include <memory>

class ShortcutsInhibitManager;
class ShortcutsInhibitor;

class WaylandInhibition : public ShortcutInhibition
{
public:
    // Inhibits shortcuts for the window that holds the widget when enabled
    explicit WaylandInhibition(QWidget *widget);
    ~WaylandInhibition() override;
    bool shortcutsAreInhibited() const override;
    void enableInhibition() override;
    void disableInhibition() override;

private:
    QWidget *const m_widget;
    // Set while enabled. Only a key for the manager, which also drops it if the window is gone.
    QWindow *m_window = nullptr;
    std::shared_ptr<ShortcutsInhibitManager> m_manager;
};

#endif
