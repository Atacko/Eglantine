// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "common/common_types.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {
class Device;
}

namespace Vulkan::Nvn {

class VertexStageGpu {
public:
    [[nodiscard]] static bool Supported(const Device& device);

    explicit VertexStageGpu(const Device& device);
    ~VertexStageGpu();

    [[nodiscard]] u64 MaxSourceRange() const {
        return max_range;
    }
    [[nodiscard]] u64 SourceAlignment() const {
        return source_alignment;
    }

    void Copy(vk::CommandBuffer cmd, VkBuffer source, u64 source_offset, u64 source_range,
              VkBuffer destination, VkBuffer tasks, u64 tasks_offset, u64 tasks_range, u32 first,
              u32 count) const;

private:
    const Device& device;
    vk::DescriptorSetLayout set_layout;
    vk::PipelineLayout pipeline_layout;
    vk::ShaderModule module;
    vk::Pipeline pipeline;
    u64 max_range{};
    u64 source_alignment{};
};

}
