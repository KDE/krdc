/*
    SPDX-FileCopyrightText: 2024 KRDC Contributors

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef SPICEHOSTSETTINGS_H
#define SPICEHOSTSETTINGS_H

#include "hostsettings.h"

class SpiceHostSettings : public HostSettings
{
public:
    enum class Resolution {
        Small,
        Medium,
        Large,
        MatchWindow,
        MatchScreen,
        Custom,
        FixedWindow, // Current window size on connect only, without dynamic resizing
    };

    explicit SpiceHostSettings(const KConfigGroup &configGroup);

    bool windowedScale() const override;
    int width() const override;
    int height() const override;

    /** Whether to enable audio playback from the remote host. */
    bool enableAudio() const;
    void setEnableAudio(bool enable);

    /** Whether the remote host may record from the local microphone. */
    bool enableMicrophone() const;
    void setEnableMicrophone(bool enable);

    Resolution resolution() const;
    void setResolution(Resolution resolution);

    /** The preferred image compression, a SpiceImageCompression value; 0 leaves it to the server. */
    int imageCompression() const;
    void setImageCompression(int compression);
};

#endif
