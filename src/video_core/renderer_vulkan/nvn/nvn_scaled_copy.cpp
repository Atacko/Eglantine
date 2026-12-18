// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#include <array>

#include "common/common_types.h"
#include "video_core/host_shaders/nvn_scaled_copy_comp_spv.h"
#include "video_core/renderer_vulkan/nvn/nvn_scaled_copy.h"
#include "video_core/vulkan_common/vulkan_device.h"

namespace Vulkan::Nvn {

namespace {

struct PushConstants {
    std::array<s32, 2> source_origin;
    std::array<s32, 2> source_size;
    std::array<s32, 2> destination_origin;
    std::array<s32, 2> destination_size;
    std::array<u32, 2> dispatch_size;
    u32 linear_filter;
};
static_assert(sizeof(PushConstants) == 44);

}

bool ScaledCopyGpu::Supported(const Device& device, VkFormat source, VkFormat destination) {
    return device.IsFormatSupported(source, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT,
                                    FormatType::Optimal) &&
           device.IsFormatSupported(destination, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT,
                                    FormatType::Optimal);
}

ScaledCopyGpu::ScaledCopyGpu(const Device& device_) : device{device_} {
    const std::array<VkDescriptorSetLayoutBinding, 2> bindings{{
        {
            .binding = 0,
            .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        },
        {
            .binding = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        },
    }};
    const auto& logical = device.GetLogical();
    set_layout = logical.CreateDescriptorSetLayout({
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
        .bindingCount = static_cast<u32>(bindings.size()),
        .pBindings = bindings.data(),
    });
    const VkPushConstantRange range{
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        .offset = 0,
        .size = sizeof(PushConstants),
    };
    pipeline_layout = logical.CreatePipelineLayout({
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = set_layout.address(),
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &range,
    });
    module = logical.CreateShaderModule({
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof(NVN_SCALED_COPY_COMP_SPV),
        .pCode = NVN_SCALED_COPY_COMP_SPV,
    });
    pipeline = logical.CreateComputePipeline(
        {
            .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                      .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                      .module = *module,
                      .pName = "main"},
            .layout = *pipeline_layout,
        },
        VK_NULL_HANDLE);
}

ScaledCopyGpu::~ScaledCopyGpu() = default;

void ScaledCopyGpu::Record(vk::CommandBuffer cmd, VkImageView source, VkImageView destination,
                           std::array<s32, 2> source_origin, std::array<s32, 2> source_size,
                           std::array<s32, 2> destination_origin,
                           std::array<s32, 2> destination_size, u32 layers,
                           bool linear_filter) const {
    const std::array<VkDescriptorImageInfo, 2> images{{
        {VK_NULL_HANDLE, source, VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, destination, VK_IMAGE_LAYOUT_GENERAL},
    }};
    const std::array<VkWriteDescriptorSet, 2> writes{{
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
            .pImageInfo = &images[0],
        },
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstBinding = 1,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            .pImageInfo = &images[1],
        },
    }};
    const PushConstants constants{
        .source_origin = source_origin,
        .source_size = source_size,
        .destination_origin = destination_origin,
        .destination_size = destination_size,
        .dispatch_size = {static_cast<u32>(destination_size[0]),
                          static_cast<u32>(destination_size[1])},
        .linear_filter = linear_filter ? 1u : 0u,
    };
    cmd.BindPipeline(VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline);
    cmd.PushDescriptorSetKHR(VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline_layout, 0, writes);
    cmd.PushConstants(*pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, constants);
    cmd.Dispatch((constants.dispatch_size[0] + 7) / 8,
                 (constants.dispatch_size[1] + 7) / 8, layers);
}

}
