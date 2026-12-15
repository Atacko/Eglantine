// SPDX-FileCopyrightText: Copyright 2025 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: 2014 Citra Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/settings_enums.h"
#include "core/frontend/emu_window.h"

namespace Core::Frontend {

static std::pair<u32, u32> ClipToScreen(u32 x, u32 y, const Common::Rectangle<u32>& screen) {
    x = (std::max)(x, screen.left);
    x = (std::min)(x, screen.right - 1);
    y = (std::max)(y, screen.top);
    y = (std::min)(y, screen.bottom - 1);
    return {x, y};
}

EmuWindow::EmuWindow() {
    // TODO: Find a better place to set this.
    config.min_client_area_size =
        std::make_pair(Layout::MinimumSize::Width, Layout::MinimumSize::Height);
    active_config = config;
}

EmuWindow::~EmuWindow() {}

std::pair<f32, f32> EmuWindow::MapToTouchScreen(u32 framebuffer_x, u32 framebuffer_y) const {
    const auto screen = GetFramebufferLayout().screen;
    const auto [clipped_x, clipped_y] = ClipToScreen(framebuffer_x, framebuffer_y, screen);
    const float x = static_cast<float>(clipped_x - screen.left) /
                    static_cast<float>(screen.GetWidth());
    const float y = static_cast<float>(clipped_y - screen.top) /
                    static_cast<float>(screen.GetHeight());

    return std::make_pair(x, y);
}

std::pair<u32, u32> EmuWindow::ClipToTouchScreen(u32 new_x, u32 new_y) const {
    return ClipToScreen(new_x, new_y, GetFramebufferLayout().screen);
}

Layout::FramebufferLayout EmuWindow::GetFramebufferLayout() const {
    std::scoped_lock lock{framebuffer_layout_mutex};
    return framebuffer_layout;
}

void EmuWindow::UpdateCurrentFramebufferLayout(u32 width, u32 height) {
    std::scoped_lock lock{framebuffer_layout_mutex};
    UpdateFramebufferLayoutLocked(width, height);
}

void EmuWindow::RefreshFramebufferLayout() {
    std::scoped_lock lock{framebuffer_layout_mutex};
    UpdateFramebufferLayoutLocked(framebuffer_layout.width, framebuffer_layout.height);
}

void EmuWindow::SetFramebufferFill(bool fill) {
    std::scoped_lock lock{framebuffer_layout_mutex};
    if (framebuffer_fill != fill) {
        framebuffer_fill = fill;
        UpdateFramebufferLayoutLocked(framebuffer_layout.width, framebuffer_layout.height);
    }
}

void EmuWindow::UpdateFramebufferLayoutLocked(u32 width, u32 height) {
    framebuffer_layout =
        framebuffer_fill ? Layout::DefaultFrameLayout(width, height, Settings::AspectRatio::Stretch)
                         : Layout::DefaultFrameLayout(width, height);
}

} // namespace Core::Frontend
