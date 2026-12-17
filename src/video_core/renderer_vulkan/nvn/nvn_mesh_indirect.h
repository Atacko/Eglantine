// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "common/common_types.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {
class Device;
}

namespace Vulkan::Nvn {

inline constexpr u32 MESH_TASKS_1D_COMMAND_SIZE = 8;
inline constexpr u32 MESH_TASKS_3D_COMMAND_SIZE = 12;

class MeshIndirectGpu {
public:
    [[nodiscard]] static bool Supported(const Device& device);

    explicit MeshIndirectGpu(const Device& device);
    ~MeshIndirectGpu();

    void Convert(vk::CommandBuffer cmd, VkBuffer source, u64 source_offset, u32 stride, u32 draws,
                 u32 dimensions, u32 max_groups, VkBuffer destination, u64 destination_offset,
                 VkBuffer parameters, u64 parameters_offset) const;

private:
    const Device& device;
    vk::DescriptorSetLayout set_layout;
    vk::PipelineLayout pipeline_layout;
    vk::ShaderModule module;
    vk::Pipeline pipeline;
};

}
