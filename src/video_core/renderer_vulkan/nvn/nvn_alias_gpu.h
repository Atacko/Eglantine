// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "common/common_types.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {
class Device;
}

namespace Vulkan::Nvn {

class AliasTransferGpu {
public:
    struct Piece {
        u32 tight_offset{};
        s32 piece_base{};
        u32 cols{};
        u32 rows{};
        u32 slices{};
        u32 bytes_per_texel{};
        u32 tile_height{};
        u32 tile_depth{};
        u32 pitch{};
        bool native_tiling{true};
    };

    enum class Mode : u32 {
        Scatter = 0,
        Gather = 1,
    };

    [[nodiscard]] static bool Supported(const Device& device);

    explicit AliasTransferGpu(const Device& device);
    ~AliasTransferGpu();

    [[nodiscard]] u64 MaxScratchBytes() const {
        return max_scratch;
    }

    void Begin(vk::CommandBuffer cmd, VkBuffer scratch, u64 size) const;

    void Dispatch(vk::CommandBuffer cmd, Mode mode, u32 window_offset, u32 window_size,
                  const Piece& piece) const;

private:
    const Device& device;
    vk::DescriptorSetLayout set_layout;
    vk::PipelineLayout pipeline_layout;
    vk::ShaderModule module;
    vk::Pipeline pipeline;
    u64 max_scratch{};
};

}
