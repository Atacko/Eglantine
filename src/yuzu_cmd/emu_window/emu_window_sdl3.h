// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: 2016 Citra Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <cstdlib>
#include <string>
#include <tuple>
#include <utility>

#ifdef __linux__
#include <chrono>
#include <fstream>
#include <memory>
#endif

#include <SDL3/SDL.h>
#include <SDL3/SDL_timer.h>

#include "core/frontend/emu_window.h"
#include "core/frontend/graphics_context.h"

namespace Core {
class System;
}

namespace InputCommon {
class InputSubsystem;
enum class MouseButton;
}

inline SDL_WindowFlags Nx2HiddenWindowFlags() {
    const char* hide = std::getenv("EDEN_NX2_HIDE_WINDOW");
    return hide != nullptr && hide[0] != '0' ? SDL_WINDOW_HIDDEN | SDL_WINDOW_NOT_FOCUSABLE
                                                         : SDL_WindowFlags{0};
}

class EmuWindow_SDL3 : public Core::Frontend::EmuWindow {
public:
    explicit EmuWindow_SDL3(InputCommon::InputSubsystem* input_subsystem_, Core::System& system_);
    ~EmuWindow_SDL3();

    bool IsOpen() const;

    void ApplyPendingTitle();

    bool IsShown() const override;

    void OnFrameDisplayed() override;

    void OnEvent(SDL_Event& event);

    void SetWindowIcon();

protected:
    void OnKeyEvent(int key, u8 state);

    InputCommon::MouseButton SDLButtonToMouseButton(u32 button) const;

    using FloatPairNonHFA = std::tuple<float, float, char>;
    FloatPairNonHFA MouseToTouchPos(s32 touch_x, s32 touch_y) const;

    void OnMouseButton(u32 button, u8 state, s32 x, s32 y);

    void OnMouseMotion(s32 x, s32 y);

    void OnFingerDown(float x, float y, std::size_t id);

    void OnFingerMotion(float x, float y, std::size_t id);

    void OnFingerUp();

    void OnResize();

    void ShowCursor(bool show_cursor);

    void Fullscreen();

    void OnMinimalClientAreaChangeRequest(std::pair<u32, u32> minimal_size) override;

    SDL_TimerID titlebar_timer{};
    std::atomic<std::string*> pending_title{};

#ifdef __linux__
    const char* benchmark_directory = std::getenv("EDEN_NX2_BENCHMARK_DIR");
    bool benchmark_trace_initialized{};
    std::ofstream benchmark_trace;
    std::chrono::steady_clock::time_point next_benchmark_sample{};
    void SampleBenchmarkPerformance();
#ifdef EGLANTINE_BENCHMARK_OVERLAY
    class BenchmarkOverlay;
    std::unique_ptr<BenchmarkOverlay> benchmark_overlay;
#endif
#else
    static constexpr const char* benchmark_directory = nullptr;
#endif

    SDL_TimerID mouse_timer;

    bool is_open = true;

    bool is_shown = true;

    SDL_Window* render_window{};

    InputCommon::InputSubsystem* input_subsystem;

    Core::System& system;
};

class DummyContext : public Core::Frontend::GraphicsContext {};
