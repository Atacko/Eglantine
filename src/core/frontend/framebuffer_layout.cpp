// SPDX-FileCopyrightText: Copyright 2025 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cmath>

#include "common/assert.h"
#include "common/settings.h"
#include "common/settings_enums.h"
#include "core/frontend/framebuffer_layout.h"

namespace Layout {

// Finds the largest size subrectangle contained in window area that is confined to the aspect ratio
static Common::Rectangle<u32> MaxRectangle(Common::Rectangle<u32> window_area, float screen_aspect_ratio) noexcept {
    const float scale = (std::min)(float(window_area.GetWidth()), float(window_area.GetHeight()) / screen_aspect_ratio);
    return Common::Rectangle<u32>{0, 0, u32(std::round(scale)), u32(std::round(scale * screen_aspect_ratio))};
}

/// @brief Factory method for constructing a default FramebufferLayout
/// @param width Window framebuffer width in pixels
/// @param height Window framebuffer height in pixels
/// @return Newly created FramebufferLayout object with default screen regions initialized
FramebufferLayout DefaultFrameLayout(u32 width, u32 height) noexcept {
    return DefaultFrameLayout(width, height, Settings::values.aspect_ratio.GetValue());
}

FramebufferLayout DefaultFrameLayout(u32 width, u32 height, Settings::AspectRatio aspect) noexcept {
    ASSERT(width > 0 && height > 0);
    Common::Rectangle<u32> const screen_window_area{0, 0, width, height};
    if (aspect == Settings::AspectRatio::Stretch) {
        return {.width = width, .height = height, .screen = screen_window_area};
    }

    auto const window_aspect_ratio = float(height) / float(width);
    auto const emulation_aspect_ratio = EmulationAspectRatio(aspect, window_aspect_ratio);
    auto screen = MaxRectangle(screen_window_area, emulation_aspect_ratio);
    if (window_aspect_ratio < emulation_aspect_ratio) {
        screen = screen.TranslateX((screen_window_area.GetWidth() - screen.GetWidth()) / 2);
    } else {
        screen = screen.TranslateY((height - screen.GetHeight()) / 2);
    }
    // The drawing code needs at least somewhat valid values for both screens
    // so just calculate them both even if the other isn't showing.
    return FramebufferLayout{
        .width = width,
        .height = height,
        .screen = screen,
        .is_srgb = false,
    };
}

DisplayWindowFit FitWindowToDisplay(s32 x, s32 y, u32 width, u32 height, u32 frame_width,
                                    u32 frame_height, u32 ui_height,
                                    Settings::AspectRatio aspect) noexcept {
    const u32 usable_width = width > frame_width ? width - frame_width : 1;
    const u32 usable_height = height > frame_height + ui_height ? height - frame_height - ui_height : 1;
    const float ratio = EmulationAspectRatio(aspect, float(usable_height) / usable_width);
    const float scale = (std::min)(float(usable_width), float(usable_height) / ratio);
    const u32 picture_width = aspect == Settings::AspectRatio::Stretch
                                  ? usable_width
                                  : (std::max)(1U, static_cast<u32>(std::floor(scale)));
    const u32 picture_height = aspect == Settings::AspectRatio::Stretch
                                   ? usable_height
                                   : (std::max)(1U, static_cast<u32>(std::floor(scale * ratio)));
    const u32 client_height = picture_height + ui_height;
    return {x + (static_cast<s32>(width) - static_cast<s32>(picture_width + frame_width)) / 2,
            y + (static_cast<s32>(height) - static_cast<s32>(client_height + frame_height)) / 2,
            picture_width, client_height};
}

DisplayWindowFit FitRequestedWindowSize(u32 picture_width, u32 picture_height, double pixel_ratio,
                                        u32 available_width, u32 available_height, u32 frame_width,
                                        u32 frame_height, u32 ui_height,
                                        Settings::AspectRatio aspect) noexcept {
    const double dpr = std::isfinite(pixel_ratio) && pixel_ratio > 0.0 ? pixel_ratio : 1.0;
    const double ratio = EmulationAspectRatio(aspect, float(picture_height) / picture_width);
    const double requested_height = picture_height / dpr;
    const double requested_width = requested_height / ratio;
    const u32 usable_width = available_width > frame_width ? available_width - frame_width : 1;
    const u32 usable_height = available_height > frame_height + ui_height
                                  ? available_height - frame_height - ui_height
                                  : 1;
    const double scale = (std::min)({1.0, usable_width / requested_width,
                                     usable_height / requested_height});
    const u32 width = (std::max)(1U, static_cast<u32>(std::floor(requested_width * scale)));
    const u32 height = (std::max)(1U, static_cast<u32>(std::floor(requested_height * scale)));
    return {0, 0, width, height + ui_height};
}

/// @brief Convenience method to determine emulation aspect ratio
/// @param aspect Represents the index of aspect ratio stored in Settings::values.aspect_ratio
/// @param window_aspect_ratio Current window aspect ratio
/// @return Emulation render window aspect ratio
float EmulationAspectRatio(Settings::AspectRatio aspect, float window_aspect_ratio) noexcept {
    switch (aspect) {
    case Settings::AspectRatio::R16_9:
        return 9.0f / 16.0f;
    case Settings::AspectRatio::R4_3:
        return 3.0f / 4.0f;
    case Settings::AspectRatio::R21_9:
        return 9.0f / 21.0f;
    case Settings::AspectRatio::R16_10:
        return 10.0f / 16.0f;
    case Settings::AspectRatio::Stretch:
        return window_aspect_ratio;
    default:
        return float(ScreenUndocked::Height) / ScreenUndocked::Width;
    }
}

} // namespace Layout
