// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "common/common_types.h"

namespace InputCommon {
class InputSubsystem;
namespace TasInput {
class Tas;
}
}

namespace Mcp {

struct GameEntry {
    std::string path;
    std::string title;
    u64 program_id = 0;
};

struct Frame {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> bgra;
};

struct PerfSnapshot {
    bool valid = false;
    double game_fps = 0.0;
    double emulation_speed = 0.0;
    double frametime_ms = 0.0;
    u32 shaders_building = 0;
};

class Host {
public:
    virtual ~Host() = default;

    [[nodiscard]] virtual std::string FrontendName() const = 0;

    [[nodiscard]] virtual PerfSnapshot GetPerfSnapshot() {
        return {};
    }

    [[nodiscard]] virtual InputCommon::InputSubsystem* GetInputSubsystem() {
        return nullptr;
    }

    [[nodiscard]] virtual std::optional<std::vector<GameEntry>> ListGames() {
        return std::nullopt;
    }

    virtual std::string BootGame([[maybe_unused]] const std::string& path) {
        return "not supported by this frontend";
    }
    virtual std::string Pause() {
        return "not supported by this frontend";
    }
    virtual std::string Resume() {
        return "not supported by this frontend";
    }
    virtual std::string Stop() {
        return "not supported by this frontend";
    }
    virtual std::string Quit() {
        return "not supported by this frontend";
    }

    virtual std::string SetDocked([[maybe_unused]] bool docked) {
        return "not supported by this frontend";
    }

    virtual std::string ApplySettings() {
        return "not supported by this frontend";
    }

    virtual std::string WithTas([[maybe_unused]] bool require_game,
                                [[maybe_unused]] std::function<void(InputCommon::TasInput::Tas&)> fn) {
        return "not supported by this frontend";
    }

    virtual std::optional<std::vector<u8>> CaptureScreenshotPng(
        [[maybe_unused]] u32 max_width, [[maybe_unused]] std::chrono::milliseconds timeout,
        std::string& error) {
        error = "not supported by this frontend";
        return std::nullopt;
    }

    virtual std::optional<Frame> CaptureFrame([[maybe_unused]] u32 width,
                                              [[maybe_unused]] std::chrono::milliseconds timeout,
                                              std::string& error) {
        error = "not supported by this frontend";
        return std::nullopt;
    }
};

}
