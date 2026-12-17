// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "common/common_types.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {
class Device;
}

namespace Vulkan::Nvn {

inline constexpr u32 QUAD_ARRAYS_COMMAND_SIZE = 16;
inline constexpr u32 QUAD_INDEXED_COMMAND_SIZE = 20;
inline constexpr u32 QUAD_INDIRECT_MAX_QUADS = 1u << 16;

class QuadIndirectGpu {
public:
    [[nodiscard]] static bool Supported(const Device& device);

    QuadIndirectGpu(const Device& device, vk::Buffer index_buffer);
    ~QuadIndirectGpu();

    void Convert(vk::CommandBuffer cmd, VkBuffer source, u64 source_offset, u32 stride, u32 draws,
                 VkBuffer destination, u64 destination_offset) const;

    [[nodiscard]] VkBuffer IndexBuffer() const {
        return *index_buffer;
    }

private:
    const Device& device;
    vk::Buffer index_buffer;
    vk::DescriptorSetLayout set_layout;
    vk::PipelineLayout pipeline_layout;
    vk::ShaderModule module;
    vk::Pipeline pipeline;
};

}
