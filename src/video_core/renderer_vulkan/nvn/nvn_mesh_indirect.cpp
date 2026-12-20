// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

#include "video_core/host_shaders/nvn_mesh_indirect_comp_spv.h"
#include "video_core/host_shaders/nvn_mesh_indirect_frag_spv.h"
#include "video_core/host_shaders/nvn_mesh_indirect_vert_spv.h"
#include "video_core/nvn/shader/nvn_driver_layout.h"
#include "video_core/renderer_vulkan/nvn/nvn_mesh_indirect.h"
#include "video_core/vulkan_common/vulkan_device.h"

namespace Vulkan::Nvn {
namespace {

struct PushConstants {
    u32 first_word;
    u32 stride_words;
    u32 draws;
    u32 dimensions;
    u32 max_groups;
};
static_assert(sizeof(PushConstants) == 20);

constexpr u32 WORKGROUP_SIZE = 64;

}

bool MeshIndirectGpu::Supported(const Device& device) {
    return device.IsKhrPushDescriptorSupported() && device.MaxPushDescriptors() >= 3;
}

MeshIndirectGpu::MeshIndirectGpu(const Device& device_) : device{device_} {
    const vk::Device& logical = device.GetLogical();
    const std::array<VkDescriptorSetLayoutBinding, 3> bindings{{
        {
            .binding = 0,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
            .pImmutableSamplers = nullptr,
        },
        {
            .binding = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
            .pImmutableSamplers = nullptr,
        },
        {
            .binding = 2,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
            .pImmutableSamplers = nullptr,
        },
    }};
    set_layout = logical.CreateDescriptorSetLayout({
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .pNext = nullptr,
        .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
        .bindingCount = static_cast<u32>(bindings.size()),
        .pBindings = bindings.data(),
    });
    const VkPushConstantRange push_range{
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        .offset = 0,
        .size = sizeof(PushConstants),
    };
    pipeline_layout = logical.CreatePipelineLayout({
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .setLayoutCount = 1,
        .pSetLayouts = set_layout.address(),
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push_range,
    });
    const std::span<const u32> code = NVN_MESH_INDIRECT_COMP_SPV;
    module = logical.CreateShaderModule({
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .codeSize = static_cast<u32>(code.size_bytes()),
        .pCode = code.data(),
    });
    pipeline = logical.CreateComputePipeline(
        VkComputePipelineCreateInfo{
            .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .stage{
                .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                .pNext = nullptr,
                .flags = 0,
                .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                .module = *module,
                .pName = "main",
                .pSpecializationInfo = nullptr,
            },
            .layout = *pipeline_layout,
            .basePipelineHandle = {},
            .basePipelineIndex = 0,
        },
        VK_NULL_HANDLE);
    const std::array<VkDescriptorSetLayoutBinding, 3> graphics_bindings{{
        {
            .binding = 0,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
            .pImmutableSamplers = nullptr,
        },
        {
            .binding = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
            .pImmutableSamplers = nullptr,
        },
        {
            .binding = 2,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
            .pImmutableSamplers = nullptr,
        },
    }};
    graphics_set_layout = logical.CreateDescriptorSetLayout({
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .pNext = nullptr,
        .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
        .bindingCount = static_cast<u32>(graphics_bindings.size()),
        .pBindings = graphics_bindings.data(),
    });
    const VkPushConstantRange graphics_push_range{
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
        .offset = 0,
        .size = sizeof(PushConstants),
    };
    graphics_pipeline_layout = logical.CreatePipelineLayout({
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .setLayoutCount = 1,
        .pSetLayouts = graphics_set_layout.address(),
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &graphics_push_range,
    });
    const std::span<const u32> vertex_code = NVN_MESH_INDIRECT_VERT_SPV;
    vertex_module = logical.CreateShaderModule({
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .codeSize = static_cast<u32>(vertex_code.size_bytes()),
        .pCode = vertex_code.data(),
    });
    const std::span<const u32> fragment_code = NVN_MESH_INDIRECT_FRAG_SPV;
    fragment_module = logical.CreateShaderModule({
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .codeSize = static_cast<u32>(fragment_code.size_bytes()),
        .pCode = fragment_code.data(),
    });
}

MeshIndirectGpu::~MeshIndirectGpu() = default;

void MeshIndirectGpu::Convert(vk::CommandBuffer cmd, VkBuffer source, u64 source_offset,
                              u32 stride, u32 draws, u32 dimensions, u32 max_groups,
                              VkBuffer destination, u64 destination_offset, VkBuffer parameters,
                              u64 parameters_offset) const {
    if (draws == 0) {
        return;
    }
    const u64 alignment = (std::max<u64>)(device.GetStorageBufferAlignment(), 4);
    const u64 source_base = source_offset / alignment * alignment;
    const u64 source_range =
        source_offset - source_base + static_cast<u64>(draws - 1) * stride +
        (dimensions == 3 ? MESH_TASKS_3D_COMMAND_SIZE : MESH_TASKS_1D_COMMAND_SIZE);
    const std::array<VkDescriptorBufferInfo, 3> buffers{{
        {.buffer = source, .offset = source_base, .range = source_range},
        {.buffer = destination,
         .offset = destination_offset,
         .range = static_cast<u64>(draws) * MESH_TASKS_3D_COMMAND_SIZE},
        {.buffer = parameters,
         .offset = parameters_offset,
         .range = static_cast<u64>(draws) * VideoCommon::Nvn::DriverMeshIndirectStride},
    }};
    std::array<VkWriteDescriptorSet, 3> writes{};
    for (u32 binding = 0; binding < writes.size(); ++binding) {
        writes[binding] = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .pNext = nullptr,
            .dstSet = VK_NULL_HANDLE,
            .dstBinding = binding,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pImageInfo = nullptr,
            .pBufferInfo = &buffers[binding],
            .pTexelBufferView = nullptr,
        };
    }
    const PushConstants constants{
        .first_word = static_cast<u32>((source_offset - source_base) / sizeof(u32)),
        .stride_words = stride / static_cast<u32>(sizeof(u32)),
        .draws = draws,
        .dimensions = dimensions,
        .max_groups = max_groups,
    };
    cmd.BindPipeline(VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline);
    cmd.PushDescriptorSetKHR(VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline_layout, 0, writes);
    cmd.PushConstants(*pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, constants);
    cmd.Dispatch((draws + WORKGROUP_SIZE - 1) / WORKGROUP_SIZE, 1, 1);
}


VkPipeline MeshIndirectGpu::GraphicsPipelineFor(VkRenderPass render_pass, u32 colors,
                                                VkSampleCountFlagBits samples) {
    for (const GraphicsPipeline& entry : graphics_pipelines) {
        if (entry.render_pass == render_pass && entry.colors == colors && entry.samples == samples) {
            return *entry.pipeline;
        }
    }
    const std::array<VkPipelineShaderStageCreateInfo, 2> stages{{
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .stage = VK_SHADER_STAGE_VERTEX_BIT,
            .module = *vertex_module,
            .pName = "main",
            .pSpecializationInfo = nullptr,
        },
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .module = *fragment_module,
            .pName = "main",
            .pSpecializationInfo = nullptr,
        },
    }};
    const VkPipelineVertexInputStateCreateInfo vertex_input{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .vertexBindingDescriptionCount = 0,
        .pVertexBindingDescriptions = nullptr,
        .vertexAttributeDescriptionCount = 0,
        .pVertexAttributeDescriptions = nullptr,
    };
    const VkPipelineInputAssemblyStateCreateInfo input_assembly{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST,
        .primitiveRestartEnable = VK_FALSE,
    };
    const VkPipelineViewportStateCreateInfo viewport{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .viewportCount = 1,
        .pViewports = nullptr,
        .scissorCount = 1,
        .pScissors = nullptr,
    };
    const VkPipelineRasterizationStateCreateInfo rasterization{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .depthClampEnable = VK_FALSE,
        .rasterizerDiscardEnable = VK_TRUE,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_CLOCKWISE,
        .depthBiasEnable = VK_FALSE,
        .depthBiasConstantFactor = 0.0f,
        .depthBiasClamp = 0.0f,
        .depthBiasSlopeFactor = 0.0f,
        .lineWidth = 1.0f,
    };
    const VkPipelineMultisampleStateCreateInfo multisample{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .rasterizationSamples = samples,
        .sampleShadingEnable = VK_FALSE,
        .minSampleShading = 0.0f,
        .pSampleMask = nullptr,
        .alphaToCoverageEnable = VK_FALSE,
        .alphaToOneEnable = VK_FALSE,
    };
    const VkPipelineDepthStencilStateCreateInfo depth_stencil{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .depthTestEnable = VK_FALSE,
        .depthWriteEnable = VK_FALSE,
        .depthCompareOp = VK_COMPARE_OP_ALWAYS,
        .depthBoundsTestEnable = VK_FALSE,
        .stencilTestEnable = VK_FALSE,
        .front = {},
        .back = {},
        .minDepthBounds = 0.0f,
        .maxDepthBounds = 1.0f,
    };
    std::array<VkPipelineColorBlendAttachmentState, 8> attachments{};
    const VkPipelineColorBlendStateCreateInfo blend{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .logicOpEnable = VK_FALSE,
        .logicOp = VK_LOGIC_OP_COPY,
        .attachmentCount = colors,
        .pAttachments = colors != 0 ? attachments.data() : nullptr,
        .blendConstants = {0.0f, 0.0f, 0.0f, 0.0f},
    };
    static constexpr std::array dynamic_states{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    const VkPipelineDynamicStateCreateInfo dynamic{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .dynamicStateCount = static_cast<u32>(dynamic_states.size()),
        .pDynamicStates = dynamic_states.data(),
    };
    vk::Pipeline created = device.GetLogical().CreateGraphicsPipeline({
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .stageCount = static_cast<u32>(stages.size()),
        .pStages = stages.data(),
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &input_assembly,
        .pTessellationState = nullptr,
        .pViewportState = &viewport,
        .pRasterizationState = &rasterization,
        .pMultisampleState = &multisample,
        .pDepthStencilState = &depth_stencil,
        .pColorBlendState = &blend,
        .pDynamicState = &dynamic,
        .layout = *graphics_pipeline_layout,
        .renderPass = render_pass,
        .subpass = 0,
        .basePipelineHandle = VK_NULL_HANDLE,
        .basePipelineIndex = 0,
    });
    const VkPipeline handle = *created;
    graphics_pipelines.push_back({render_pass, colors, samples, std::move(created)});
    return handle;
}

bool MeshIndirectGpu::RecordGraphicsConvert(vk::CommandBuffer cmd, VkRenderPass render_pass,
                                            u32 colors, VkSampleCountFlagBits samples,
                                            VkBuffer source, u64 source_offset, u32 stride,
                                            u32 draws, u32 dimensions, u32 max_groups,
                                            VkBuffer destination, u64 destination_offset,
                                            VkBuffer parameters, u64 parameters_offset) {
    VkPipeline pipeline_handle{};
    try {
        pipeline_handle = GraphicsPipelineFor(render_pass, colors, samples);
    } catch (const vk::Exception&) {
        return false;
    }
    const u64 alignment = (std::max<u64>)(device.GetStorageBufferAlignment(), 4);
    const u64 source_base = source_offset / alignment * alignment;
    const u64 source_range =
        source_offset - source_base + static_cast<u64>(draws - 1) * stride +
        (dimensions == 3 ? MESH_TASKS_3D_COMMAND_SIZE : MESH_TASKS_1D_COMMAND_SIZE);
    const std::array<VkDescriptorBufferInfo, 3> buffers{{
        {.buffer = source, .offset = source_base, .range = source_range},
        {.buffer = destination,
         .offset = destination_offset,
         .range = static_cast<u64>(draws) * MESH_TASKS_3D_COMMAND_SIZE},
        {.buffer = parameters,
         .offset = parameters_offset,
         .range = static_cast<u64>(draws) * VideoCommon::Nvn::DriverMeshIndirectStride},
    }};
    std::array<VkWriteDescriptorSet, 3> writes{};
    for (u32 binding = 0; binding < writes.size(); ++binding) {
        writes[binding] = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .pNext = nullptr,
            .dstSet = VK_NULL_HANDLE,
            .dstBinding = binding,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pImageInfo = nullptr,
            .pBufferInfo = &buffers[binding],
            .pTexelBufferView = nullptr,
        };
    }
    const PushConstants constants{
        .first_word = static_cast<u32>((source_offset - source_base) / sizeof(u32)),
        .stride_words = stride / static_cast<u32>(sizeof(u32)),
        .draws = draws,
        .dimensions = dimensions,
        .max_groups = max_groups,
    };
    const VkViewport viewport{0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, {1, 1}};
    cmd.BindPipeline(VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_handle);
    cmd.SetViewport(0, std::span{&viewport, 1});
    cmd.SetScissor(0, std::span{&scissor, 1});
    cmd.PushDescriptorSetKHR(VK_PIPELINE_BIND_POINT_GRAPHICS, *graphics_pipeline_layout, 0, writes);
    cmd.PushConstants(*graphics_pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(constants),
                      &constants);
    cmd.Draw(draws, 1, 0, 0);
    return true;
}

}
