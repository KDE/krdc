/*
    SPDX-FileCopyrightText: 2007 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef VNCHOSTSETTINGS_H
#define VNCHOSTSETTINGS_H

#include "hostsettings.h"
#include "settings.h"
#include "vncquality.h"

class VncHostSettings : public HostSettings
{
public:
    explicit VncHostSettings(const KConfigGroup &configGroup);

    bool windowedScale() const override;
    void setWindowedScale(bool scale) override;
    bool showLocalCursor() const override;

    /** Whether the remote desktop follows the size of the window, if the server allows it. */
    bool resizeDesktop() const;
    void setResizeDesktop(bool resize);

    void setQualityPreset(VncQualityPreset preset);
    VncQualityPreset qualityPreset() const;

    void setColorDepth(VncColorDepth value);
    VncColorDepth colorDepth() const;
    VncColorDepth resolvedColorDepth() const;

    void setCompressLevel(int level);
    int compressLevel() const;

    void setEnableJpeg(bool enable);
    bool enableJpeg() const;

    void setJpegQuality(int quality);
    int jpegQuality() const;

    VncQualitySettings effectiveQualitySettings() const;

    bool dontCopyPasswords() const;
    void setDontCopyPasswords(bool value);

    int scrollMultiplier() const;
    void setScrollMultiplier(int multiplier);
};

/**
 * Older versions only saved VNC/Quality without the compression and JPEG keys.
 * Keep the default group's values aligned with a saved preset once.
 */
inline void migrateVncDefaults()
{
    KConfigSkeleton *settings = Settings::self();
    KConfigGroup group = settings->config()->group(QStringLiteral("VNC"));
    if (group.readEntry("defaultsMigrated", false)) {
        return;
    }
    group.writeEntry("defaultsMigrated", true);
    const auto preset = static_cast<VncQualityPreset>(qBound(0, Settings::quality(), int(VncQualityPreset::Custom)));
    if (group.hasKey("Quality") && preset != VncQualityPreset::Custom && preset != VncQualityPreset::Medium) {
        const VncQualitySettings values = vncPresetSettings(preset);
        Settings::setVncCompressLevel(values.compressLevel);
        Settings::setVncEnableJpeg(values.enableJpeg);
        Settings::setVncJpegQuality(values.jpegQuality);
        for (const QString &name : {QStringLiteral("VncCompressLevel"), QStringLiteral("VncEnableJpeg"), QStringLiteral("VncJpegQuality")}) {
            settings->findItem(name)->writeConfig(settings->config());
        }
    }
    settings->config()->sync();
}

#endif
