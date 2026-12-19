/*
    SPDX-FileCopyrightText: 2007 Urs Wolfer <uwolfer@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef VNCHOSTPREFERENCES_H
#define VNCHOSTPREFERENCES_H

#include "hostpreferences.h"
#include "vncquality.h"
#include "vncsettingsform.h"

class VncHostPreferences : public HostPreferences
{
    Q_OBJECT

public:
    explicit VncHostPreferences(KConfigGroup configGroup, QObject *parent = nullptr);
    ~VncHostPreferences() override;

    bool windowedScale() override;
    int width() override;
    int height() override;

    void setQualityPreset(VncQualityPreset preset);
    VncQualityPreset qualityPreset() const;

    void setColorDepth(VncColorDepth colorDepth);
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
    void setDontCopyPasswords(bool dontCopyPasswords);

    int scrollMultiplier() const;
    void setScrollMultiplier(int multiplier);

protected:
    void acceptConfig() override;

    QWidget *createProtocolSpecificConfigPage(QWidget *sshTunnelWidget) override;

private:
    VncSettingsForm m_form;
};

#endif
