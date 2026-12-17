// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "common/common_types.h"

namespace VideoCommon::ShaderWarm {


constexpr u32 WarmCacheVersion = 48;

constexpr u32 WarmBuilderVersion = 6;

using ComputeKey = std::array<u8, 24>;

struct LoweredCode {
    std::vector<u8> code;
    u32 texture_buffer{~0U};
};

std::optional<std::string> LowerProgram(std::span<const u8> program, LoweredCode& out);

u64 StageHash(std::span<const u8> code);

struct ComputeControl {
    std::array<u32, 3> workgroup{};
    u32 shared_memory{};
    u32 local_memory{};
};

std::optional<ComputeControl> ReadComputeControl(std::span<const u8> control);

std::vector<u8> ComputeEntry(const LoweredCode& lowered, const ComputeControl& control,
                             ComputeKey& key);

}
