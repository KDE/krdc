/*
    SPDX-FileCopyrightText: 2024 KRDC Contributors

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "spicehostpreferences.h"
#include "settings.h"
#include "spicesettingsform.h"

#include <QGuiApplication>
#include <QScreen>
#include <QWindow>

static const char enable_audio_config_key[] = "enableAudio";
static const char resolution_config_key[] = "resolution";

SpiceHostPreferences::SpiceHostPreferences(KConfigGroup configGroup, QObject *parent)
    : HostPreferences(configGroup, parent)
{
    // HostPreferences doesn't know the SPICE defaults, so a host without its own values starts with them.
    if (!m_configGroup.hasKey("windowedScale")) {
        setWindowedScale(Settings::spiceScaleToWindow());
    }
    if (!m_configGroup.hasKey("width")) {
        setWidth(Settings::spiceWidth());
    }
    if (!m_configGroup.hasKey("height")) {
        setHeight(Settings::spiceHeight());
    }
}

SpiceHostPreferences::~SpiceHostPreferences()
{
}

QWidget *SpiceHostPreferences::createProtocolSpecificConfigPage(QWidget *sshTunnelWidget)
{
    QWidget *spicePage = new QWidget();
    spiceUi.setupUi(spicePage);
    if (sshTunnelWidget) {
        spiceUi.sshTunnelLayout->addWidget(sshTunnelWidget);
    } else {
        spiceUi.networkSection->hide();
    }
    addQuickSetting(spiceUi.resolutionField);
    addQuickSetting(spiceUi.kcfg_SpiceEnableAudio);

    spiceUi.kcfg_SpiceEnableAudio->setChecked(enableAudio());
    spiceUi.kcfg_SpiceResolution->setCurrentIndex(int(resolution()));
    spiceUi.kcfg_SpiceWidth->setValue(width());
    spiceUi.kcfg_SpiceHeight->setValue(height());
    spiceUi.kcfg_SpiceScaleToWindow->setChecked(windowedScale());

    setupSpiceSettingsForm(spiceUi);
    updateWidthHeight(resolution());

    connect(spiceUi.kcfg_SpiceResolution, &QComboBox::currentIndexChanged, this, [this](int index) {
        updateWidthHeight(Resolution(index));
    });

    return spicePage;
}

void SpiceHostPreferences::updateWidthHeight(Resolution res)
{
    switch (res) {
    case Resolution::Small:
        spiceUi.kcfg_SpiceWidth->setValue(1280);
        spiceUi.kcfg_SpiceHeight->setValue(720);
        break;
    case Resolution::Medium:
        spiceUi.kcfg_SpiceWidth->setValue(1600);
        spiceUi.kcfg_SpiceHeight->setValue(900);
        break;
    case Resolution::Large:
        spiceUi.kcfg_SpiceWidth->setValue(1920);
        spiceUi.kcfg_SpiceHeight->setValue(1080);
        break;
    case Resolution::MatchWindow: {
        auto *window = qApp->activeWindow();
        if (window && window->parentWidget())
            window = window->parentWidget();
        if (window) {
            spiceUi.kcfg_SpiceWidth->setValue(window->width() * window->devicePixelRatio());
            spiceUi.kcfg_SpiceHeight->setValue(window->height() * window->devicePixelRatio());
        }
        break;
    }
    case Resolution::MatchScreen: {
        QWindow *win = spiceUi.kcfg_SpiceWidth->window()->windowHandle();
        QScreen *screen = win ? win->screen() : qGuiApp->primaryScreen();
        const QSize size = screen->size() * screen->devicePixelRatio();
        spiceUi.kcfg_SpiceWidth->setValue(size.width());
        spiceUi.kcfg_SpiceHeight->setValue(size.height());
        break;
    }
    case Resolution::Custom:
    default:
        break;
    }
}

void SpiceHostPreferences::acceptConfig()
{
    HostPreferences::acceptConfig();
    setEnableAudio(spiceUi.kcfg_SpiceEnableAudio->isChecked());
    setResolution(Resolution(spiceUi.kcfg_SpiceResolution->currentIndex()));
    setWidth(spiceUi.kcfg_SpiceWidth->value());
    setHeight(spiceUi.kcfg_SpiceHeight->value());
    setWindowedScale(spiceUi.kcfg_SpiceScaleToWindow->isChecked());
}

bool SpiceHostPreferences::enableAudio() const
{
    return m_configGroup.readEntry(enable_audio_config_key, Settings::spiceEnableAudio());
}

void SpiceHostPreferences::setEnableAudio(bool enable)
{
    m_configGroup.writeEntry(enable_audio_config_key, enable);
}

SpiceHostPreferences::Resolution SpiceHostPreferences::resolution() const
{
    return Resolution(m_configGroup.readEntry(resolution_config_key, Settings::spiceResolution()));
}

void SpiceHostPreferences::setResolution(Resolution res)
{
    m_configGroup.writeEntry(resolution_config_key, int(res));
}
