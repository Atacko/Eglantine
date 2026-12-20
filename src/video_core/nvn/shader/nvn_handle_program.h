// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later


#pragma once

#include <algorithm>
#include <array>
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

[[nodiscard]] constexpr std::array<u32, 4> StorageTableEntry(u64 address, u64 size) {
    return {static_cast<u32>(address), static_cast<u32>(address >> 32),
            static_cast<u32>((std::min<u64>)(size, 0xFFFFFFFFull)), 0};
}

template <typename Bindings>
[[nodiscard]] u32 ReadStorageTableWord(ShaderStage stage, const Bindings& storage, u32 offset) {
    const u32 base = StorageBufferBase(stage);
    if (offset < base || offset % sizeof(u32) != 0) {
        return 0;
    }
    const u32 slot = (offset - base) / StorageBufferStride;
    if (slot >= StorageBufferSlots || slot >= storage.size()) {
        return 0;
    }
    const auto& binding = storage[slot];
    const auto entry = StorageTableEntry(binding.address, binding.size);
    return entry[((offset - base) % StorageBufferStride) / sizeof(u32)];
}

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
