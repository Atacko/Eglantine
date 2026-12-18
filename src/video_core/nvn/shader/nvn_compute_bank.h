// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later


#pragma once

#include <array>
#include <span>
#include <vector>

#include "common/common_types.h"
#include "video_core/nvn/record.h"
#include "video_core/nvn/shader/nvn_program_map.h"

namespace VideoCommon::Nvn {

struct ComputeBankInputs {
    std::span<const BufferRange> uniform_buffers;
    std::span<const BufferRange> storage_buffers;
    std::span<const u8> push_constants;
    std::span<const u64> textures;
    std::span<const u64> images;
    std::array<u32, 3> group_counts{};
    std::span<const u64> separate_textures;
    std::span<const u64> separate_samplers;
};

[[nodiscard]] u32 ComputeBankSize(const ComputeDriverLayout& layout) noexcept;

void FillComputeDriverBank(const ComputeDriverLayout& layout, const ComputeBankInputs& inputs,
                           std::span<u8> out);

[[nodiscard]] std::vector<u8> BuildComputeDriverBank(const ComputeDriverLayout& layout,
                                                     const ComputeBankInputs& inputs);

}
