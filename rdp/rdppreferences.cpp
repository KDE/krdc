/*
    SPDX-FileCopyrightText: 2008 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "rdppreferences.h"
#include "remoteviewfactory.h"
#include "settings.h"

#include "rdpsettingsform.h"

K_PLUGIN_CLASS(RdpPreferences)

static int defaultKeyboardLayout()
{
    return Settings::self()->findItem(QStringLiteral("KeyboardLayout"))->getDefault().toInt();
}

static int defaultResolution()
{
    return Settings::self()->findItem(QStringLiteral("Resolution"))->getDefault().toInt();
}

RdpPreferences::RdpPreferences(QObject *parent)
    : KCModule(parent)
{
    migrateRdpDefaults();

    m_ui.setupUi(widget());
    // An SSH tunnel is set up per host.
    m_ui.sshTunnelSection->hide();
    setupRdpSettingsForm(m_ui);
    alignLabelColumns(widget());

    // The list order and radio layout differ from the stored values, so these are not managed by addConfig().
    m_ui.kcfg_KeyboardLayout->setObjectName(QStringLiteral("keyboardLayout"));
    connect(m_ui.kcfg_KeyboardLayout, &QComboBox::currentIndexChanged, this, &RdpPreferences::updateUnmanagedState);
    connect(m_ui.dynamicResolutionRadio, &QRadioButton::toggled, this, &RdpPreferences::updateUnmanagedState);
    connect(m_ui.fixedResolutionRadio, &QRadioButton::toggled, this, &RdpPreferences::updateUnmanagedState);
    connect(m_ui.allScreensRadio, &QRadioButton::toggled, this, &RdpPreferences::updateUnmanagedState);
    connect(m_ui.fixedResolutionCombo, &QComboBox::currentIndexChanged, this, &RdpPreferences::updateUnmanagedState);

    addConfig(Settings::self(), widget());
}

RdpPreferences::~RdpPreferences()
{
}

void RdpPreferences::load()
{
    KCModule::load();
    m_ui.kcfg_KeyboardLayout->setCurrentIndex(RdpHostPreferences::keyboardLayoutRow(Settings::keyboardLayout()));
    applyResolutionToForm(m_ui, RdpHostPreferences::Resolution(Settings::resolution()));
    updateUnmanagedState();
}

void RdpPreferences::save()
{
    KCModule::save();
    Settings::setKeyboardLayout(RdpHostPreferences::keyboardLayoutFromRow(m_ui.kcfg_KeyboardLayout->currentIndex()));
    Settings::setResolution(int(resolutionFromForm(m_ui)));
    Settings::self()->save();
    updateUnmanagedState();
}

void RdpPreferences::defaults()
{
    KCModule::defaults();
    m_ui.kcfg_KeyboardLayout->setCurrentIndex(RdpHostPreferences::keyboardLayoutRow(defaultKeyboardLayout()));
    applyResolutionToForm(m_ui, RdpHostPreferences::Resolution(defaultResolution()));
    updateUnmanagedState();
}

void RdpPreferences::updateUnmanagedState()
{
    const int keyboardLayout = RdpHostPreferences::keyboardLayoutFromRow(m_ui.kcfg_KeyboardLayout->currentIndex());
    const int resolution = int(resolutionFromForm(m_ui));
    unmanagedWidgetChangeState(keyboardLayout != Settings::keyboardLayout() || resolution != Settings::resolution());
    unmanagedWidgetDefaultState(keyboardLayout == defaultKeyboardLayout() && resolution == defaultResolution());
}

#include "rdppreferences.moc"
