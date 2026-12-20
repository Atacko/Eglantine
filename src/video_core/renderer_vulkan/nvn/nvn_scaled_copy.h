// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>

#include "common/common_types.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {
class Device;
}

namespace Vulkan::Nvn {

class ScaledCopyGpu {
public:
    [[nodiscard]] static bool Supported(const Device& device, VkFormat source,
                                        VkFormat destination);

    explicit ScaledCopyGpu(const Device& device);
    ~ScaledCopyGpu();

    void Record(vk::CommandBuffer cmd, VkImageView source, VkImageView destination,
                std::array<s32, 2> source_origin, std::array<s32, 2> source_size,
                std::array<s32, 2> destination_origin, std::array<s32, 2> destination_size,
                u32 layers, bool linear_filter) const;

private:
    const Device& device;
    vk::DescriptorSetLayout set_layout;
    vk::PipelineLayout pipeline_layout;
    vk::ShaderModule module;
    vk::Pipeline pipeline;
};

}
