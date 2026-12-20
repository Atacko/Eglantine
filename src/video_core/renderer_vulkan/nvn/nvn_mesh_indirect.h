// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <vector>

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

    bool RecordGraphicsConvert(vk::CommandBuffer cmd, VkRenderPass render_pass, u32 colors,
                               VkSampleCountFlagBits samples, VkBuffer source, u64 source_offset,
                               u32 stride, u32 draws, u32 dimensions, u32 max_groups,
                               VkBuffer destination, u64 destination_offset, VkBuffer parameters,
                               u64 parameters_offset);

private:
    struct GraphicsPipeline {
        VkRenderPass render_pass;
        u32 colors;
        VkSampleCountFlagBits samples;
        vk::Pipeline pipeline;
    };

    VkPipeline GraphicsPipelineFor(VkRenderPass render_pass, u32 colors, VkSampleCountFlagBits samples);

    const Device& device;
    vk::DescriptorSetLayout set_layout;
    vk::PipelineLayout pipeline_layout;
    vk::ShaderModule module;
    vk::Pipeline pipeline;
    vk::DescriptorSetLayout graphics_set_layout;
    vk::PipelineLayout graphics_pipeline_layout;
    vk::ShaderModule vertex_module;
    vk::ShaderModule fragment_module;
    std::vector<GraphicsPipeline> graphics_pipelines;
};

}
