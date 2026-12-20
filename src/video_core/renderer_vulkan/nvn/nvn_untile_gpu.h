// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <span>

#include "common/common_types.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {
class Device;
}

namespace Vulkan::Nvn {

class UntileGpu {
public:
    struct Piece {
        u64 input_offset{};
        u64 output_offset{};
        u32 columns{};
        u32 rows{};
        u32 slices{1};
        u32 bytes_per_block{};
        u32 tile_height{};
        u32 tile_depth{};
        bool native_tiling{true};
    };

    struct Params {
        u32 element_log2{};
        u32 elements_x{};
        u32 elements_y{};
        u32 elements_z{};
        u32 slice_size{};
        u32 block_size{};
        u32 x_shift{};
    };

    [[nodiscard]] static bool Supported(const Device& device);

    [[nodiscard]] static u64 InputSize(const Piece& piece);
    [[nodiscard]] static u64 OutputSize(const Piece& piece);
    [[nodiscard]] static bool Fits(const Piece& piece);
    [[nodiscard]] static Params MakeParams(const Piece& piece);

    explicit UntileGpu(const Device& device);
    ~UntileGpu();

    [[nodiscard]] u64 OffsetAlignment() const {
        return offset_alignment;
    }
    [[nodiscard]] u64 MaxRange() const {
        return max_range;
    }

    void Record(vk::CommandBuffer cmd, VkBuffer input, VkBuffer output,
                std::span<const Piece> pieces) const;

private:
    const Device& device;
    vk::DescriptorSetLayout set_layout;
    vk::PipelineLayout pipeline_layout;
    vk::ShaderModule module;
    vk::Pipeline pipeline;
    u64 offset_alignment{16};
    u64 max_range{};
};

}
