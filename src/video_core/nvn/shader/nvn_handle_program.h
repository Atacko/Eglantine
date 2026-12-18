// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later


#pragma once

#include <algorithm>
#include <optional>
#include <span>

#include "common/common_types.h"
#include "shader_recompiler/shader_info.h"
#include "video_core/nvn/shader/nvn_driver_layout.h"

namespace VideoCommon::Nvn {

struct HandleProgramBuffer {
    u64 address{};
    u64 size{};
};

template <typename ReadUniform, typename Storage, typename ReadMemory>
[[nodiscard]] std::optional<u32> EvaluateHandleProgram(std::span<const u32> code,
                                                       u64 storage_alignment,
                                                       ReadUniform&& read_uniform, Storage&& storage,
                                                       ReadMemory&& read_memory,
                                                       u32 element = 0) {
    const u64 alignment = (std::max)(storage_alignment, u64{1});
    return Shader::EvaluateHandleProgram(
        code,
        [&](u32 bank, u32 offset) -> u32 { return read_uniform(bank, offset); },
        [&](u32 index, u32 offset) -> u32 {
            const HandleProgramBuffer buffer = storage(index);
            if (buffer.address == 0) {
                return 0;
            }
            const u64 base = buffer.address & ~(alignment - 1);
            const u64 end = buffer.address - base + buffer.size;
            if (u64{offset} + sizeof(u32) > end) {
                return 0;
            }
            return read_memory(base + offset).value_or(0);
        },
        element);
}

}
