/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef VNCQUALITY_H
#define VNCQUALITY_H

inline constexpr int vncMinQualityLevel = 0;
inline constexpr int vncMaxQualityLevel = 9;

enum class VncQualityPreset {
    High = 0,
    Medium = 1,
    Low = 2,
    Custom = 3,
};

enum class VncColorDepth {
    Auto = 0,
    TrueColor24 = 1,
    HighColor16 = 2,
    LowColor8 = 3,
};

struct VncQualitySettings {
    int compressLevel = 5;
    bool enableJpeg = true;
    int jpegQuality = 7;

    constexpr bool operator==(const VncQualitySettings &) const = default;
};

constexpr VncQualitySettings vncPresetSettings(VncQualityPreset preset)
{
    switch (preset) {
    case VncQualityPreset::High:
        return {1, false, 9};
    case VncQualityPreset::Low:
        return {9, false, 1};
    case VncQualityPreset::Medium:
    case VncQualityPreset::Custom:
    default:
        return {5, true, 7};
    }
}

constexpr VncColorDepth vncResolvedColorDepth(VncColorDepth setting, VncQualityPreset preset)
{
    if (setting != VncColorDepth::Auto) {
        return setting;
    }
    return preset == VncQualityPreset::Low ? VncColorDepth::LowColor8 : VncColorDepth::TrueColor24;
}

constexpr bool vncColorDepthSupportsJpeg(VncColorDepth resolvedDepth)
{
    // libvncclient does not support Tight encoding (and therefore JPEG) with 8-bit color.
    return resolvedDepth != VncColorDepth::LowColor8;
}

#endif
