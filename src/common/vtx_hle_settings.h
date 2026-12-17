// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <span>
#include <string_view>

#include "common/common_types.h"
#include "common/settings_enums.h"


namespace Settings::VtxHle {

enum class Reason : u8 {
    EmulatedGpuOnly,
    NotYetSupported,
};

struct Entry {
    std::string_view key;
    Reason reason;
};

[[nodiscard]] std::span<const Entry> Unapplied();

[[nodiscard]] const Entry* Find(std::string_view key);

struct PathQuery {
    bool game_running{};
    bool running_hle{};
    GraphicsPath selected{GraphicsPath::Emulated};
    bool vulkan{true};
    bool switch2_program{true};
    const char* environment{};
};

[[nodiscard]] bool IsActive(const PathQuery& query);

}
