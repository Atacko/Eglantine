// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <array>
#include <bit>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <numbers>
#include <span>

#include "common/alignment.h"
#include "common/div_ceil.h"
#include "common/logging.h"
#include "video_core/fsr.h"
#include "video_core/host_shaders/fsr3_upscaler_accumulate_comp_spv.h"
#include "video_core/host_shaders/fsr3_upscaler_accumulate_ldr_comp_spv.h"
#include "video_core/host_shaders/fsr3_upscaler_accumulate_sharpen_comp_spv.h"
#include "video_core/host_shaders/fsr3_upscaler_accumulate_sharpen_ldr_comp_spv.h"
#include "video_core/host_shaders/fsr3_upscaler_luma_instability_comp_spv.h"
#include "video_core/host_shaders/fsr3_upscaler_luma_instability_ldr_comp_spv.h"
#include "video_core/host_shaders/fsr3_upscaler_luma_pyramid_comp_spv.h"
#include "video_core/host_shaders/fsr3_upscaler_luma_pyramid_ldr_comp_spv.h"
#include "video_core/host_shaders/fsr3_upscaler_luma_pyramid_nowave_comp_spv.h"
#include "video_core/host_shaders/fsr3_upscaler_luma_pyramid_nowave_ldr_comp_spv.h"
#include "video_core/host_shaders/fsr3_upscaler_prepare_inputs_comp_spv.h"
#include "video_core/host_shaders/fsr3_upscaler_prepare_inputs_ldr_comp_spv.h"
#include "video_core/host_shaders/fsr3_upscaler_prepare_reactivity_comp_spv.h"
#include "video_core/host_shaders/fsr3_upscaler_prepare_reactivity_ldr_comp_spv.h"
#include "video_core/host_shaders/fsr3_upscaler_rcas_comp_spv.h"
#include "video_core/host_shaders/fsr3_upscaler_rcas_ldr_comp_spv.h"
#include "video_core/host_shaders/fsr3_upscaler_shading_change_comp_spv.h"
#include "video_core/host_shaders/fsr3_upscaler_shading_change_ldr_comp_spv.h"
#include "video_core/host_shaders/fsr3_upscaler_shading_change_pyramid_comp_spv.h"
#include "video_core/host_shaders/fsr3_upscaler_shading_change_pyramid_ldr_comp_spv.h"
#include "video_core/host_shaders/fsr3_upscaler_shading_change_pyramid_nowave_comp_spv.h"
#include "video_core/host_shaders/fsr3_upscaler_shading_change_pyramid_nowave_ldr_comp_spv.h"
#include "video_core/renderer_vulkan/nvn/nvn_fsr3_gpu.h"
#include "video_core/vulkan_common/vulkan_device.h"
#include "video_core/vulkan_common/vulkan_memory_allocator.h"

namespace Vulkan::Nvn {
namespace {

struct Constants {
    std::array<s32, 2> render_size;
    std::array<s32, 2> previous_render_size;
    std::array<s32, 2> upscale_size;
    std::array<s32, 2> previous_upscale_size;
    std::array<s32, 2> max_render_size;
    std::array<s32, 2> max_upscale_size;
    std::array<f32, 4> device_to_view_depth;
    std::array<f32, 2> jitter;
    std::array<f32, 2> previous_jitter;
    std::array<f32, 2> motion_vector_scale;
    std::array<f32, 2> downscale_factor;
    std::array<f32, 2> motion_vector_jitter_cancellation;
    f32 tan_half_fov;
    f32 jitter_phase_count;
    f32 delta_time;
    f32 delta_pre_exposure;
    f32 view_space_to_meters;
    f32 frame_index;
    f32 velocity_factor;
    f32 reactiveness_scale;
    f32 shading_change_scale;
    f32 accumulation_added_per_frame;
    f32 min_disocclusion_accumulation;
};
static_assert(sizeof(Constants) == 148);

struct SpdConstants {
    u32 mips;
    u32 num_work_groups;
    std::array<u32, 2> work_group_offset;
    std::array<u32, 2> render_size;
};

struct RcasConstants {
    std::array<u32, 4> config;
};

enum class Kind : u8 { Texture, Image, Uniform };
constexpr Kind T = Kind::Texture;
constexpr Kind I = Kind::Image;
constexpr Kind U = Kind::Uniform;

constexpr std::array PREPARE_INPUTS{T, T, T, I, I, I, I, I, U};
constexpr std::array LUMA_PYRAMID{T, T, I, I, I, I, I, I, I, I, I, U, U};
constexpr std::array SHADING_CHANGE_PYRAMID{T, T, T, T, I, I, I, I, I, I, I, U, U};
constexpr std::array SHADING_CHANGE{T, I, U};
constexpr std::array PREPARE_REACTIVITY{T, T, T, T, T, T, T, T, T, I, I, I, U};
constexpr std::array LUMA_INSTABILITY{T, T, T, T, T, T, T, I, I, U};
constexpr std::array ACCUMULATE{T, T, T, T, T, T, T, T, T, I, I, I, U};
constexpr std::array RCAS{T, T, I, U, U};

enum PassId : size_t {
    PassPrepareInputs,
    PassLumaPyramid,
    PassShadingChangePyramid,
    PassShadingChange,
    PassPrepareReactivity,
    PassLumaInstability,
    PassAccumulate,
    PassAccumulateSharpen,
    PassRcas,
    PassCount,
};

constexpr u32 SPD_STORED_MIPS = 6;
constexpr f32 CAMERA_NEAR = 0.1f;
constexpr f32 CAMERA_FOV = 60.0f * std::numbers::pi_v<f32> / 180.0f;

constexpr VkImageSubresourceRange ALL_LEVELS{
    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
    .baseMipLevel = 0,
    .levelCount = VK_REMAINING_MIP_LEVELS,
    .baseArrayLayer = 0,
    .layerCount = 1,
};

struct Resource {
    VkImageView view{};
    VkBuffer buffer{};
    VkDeviceSize offset{};
    VkDeviceSize size{};
};

struct Texture {
    vk::Image image;
    vk::ImageView view;
    std::vector<vk::ImageView> levels;
};

struct DispatchKeepalive {
    vk::DescriptorPool pool;
    vk::DescriptorSets sets;
    vk::Buffer upload;
};

constexpr VkMemoryBarrier MemoryBarrier(VkAccessFlags src, VkAccessFlags dst) {
    return VkMemoryBarrier{
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .pNext = nullptr,
        .srcAccessMask = src,
        .dstAccessMask = dst,
    };
}

s32 JitterPhaseCount(u32 render_width, u32 display_width) {
    const f32 ratio = static_cast<f32>(display_width) / static_cast<f32>(render_width);
    return static_cast<s32>(8.0f * ratio * ratio);
}

Texture MakeTexture(const Device& device, MemoryAllocator& allocator, VkFormat format, u32 width,
                    u32 height, u32 levels = 1, VkImageUsageFlags extra_usage = 0) {
    Texture texture;
    texture.image = allocator.CreateImage(VkImageCreateInfo{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = format,
        .extent = {(std::max)(width, 1u), (std::max)(height, 1u), 1},
        .mipLevels = levels,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = static_cast<VkImageUsageFlags>(
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | extra_usage |
            (format == VK_FORMAT_R16_SNORM ? 0 : VK_IMAGE_USAGE_STORAGE_BIT)),
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0,
        .pQueueFamilyIndices = nullptr,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    });
    const auto view = [&](u32 base_level, u32 level_count) {
        return device.GetLogical().CreateImageView(VkImageViewCreateInfo{
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .image = *texture.image,
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = format,
            .components{},
            .subresourceRange{
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = base_level,
                .levelCount = level_count,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
        });
    };
    texture.view = view(0, levels);
    if (levels > 1) {
        for (u32 level = 0; level < levels; ++level) {
            texture.levels.push_back(view(level, 1));
        }
    }
    return texture;
}

}

struct Fsr3Gpu::Pass {
    std::vector<Kind> kinds;
    vk::DescriptorSetLayout set_layout;
    vk::PipelineLayout pipeline_layout;
    vk::ShaderModule module;
    vk::Pipeline pipeline;

    Pass(const Device& device, std::span<const Kind> kinds_, std::span<const u32> code,
         const std::array<VkSampler, 2>& samplers)
        : kinds(kinds_.begin(), kinds_.end()) {
        const vk::Device& logical = device.GetLogical();
        std::vector<VkDescriptorSetLayoutBinding> bindings;
        bindings.reserve(kinds.size() + samplers.size());
        for (u32 binding = 0; binding < kinds.size(); ++binding) {
            VkDescriptorType type{};
            switch (kinds[binding]) {
            case Kind::Texture:
                type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
                break;
            case Kind::Image:
                type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
                break;
            case Kind::Uniform:
                type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
                break;
            }
            bindings.push_back({
                .binding = binding,
                .descriptorType = type,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
                .pImmutableSamplers = nullptr,
            });
        }
        for (u32 index = 0; index < samplers.size(); ++index) {
            bindings.push_back({
                .binding = 1000 + index,
                .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
                .pImmutableSamplers = &samplers[index],
            });
        }
        set_layout = logical.CreateDescriptorSetLayout({
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .bindingCount = static_cast<u32>(bindings.size()),
            .pBindings = bindings.data(),
        });
        pipeline_layout = logical.CreatePipelineLayout({
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .setLayoutCount = 1,
            .pSetLayouts = set_layout.address(),
            .pushConstantRangeCount = 0,
            .pPushConstantRanges = nullptr,
        });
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
    }
};

struct Fsr3Gpu::Resources {
    std::array<Texture, 2> accumulation;
    std::array<Texture, 2> luma;
    std::array<Texture, 2> luma_history;
    std::array<Texture, 2> internal_upscaled;
    Texture farthest_depth;
    Texture shading_change;
    Texture new_locks;
    Texture spd_mips;
    Texture farthest_depth_mip1;
    Texture dilated_motion_vectors;
    Texture dilated_depth;
    Texture previous_nearest_depth;
    Texture dilated_reactive_masks;
    Texture frame_info;
    Texture spd_atomic;
    Texture lanczos_lut;
    Texture default_reactive;
    Texture unit_exposure;
    Texture output;
};

bool Fsr3Gpu::Supported(const Device& device) {
    if (!device.IsStorageImageExtendedFormatsSupported()) {
        return false;
    }
    constexpr VkFormatFeatureFlags storage =
        VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    for (const VkFormat format :
         {VK_FORMAT_R8_UNORM, VK_FORMAT_R16_SFLOAT, VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_R32_SFLOAT,
          VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT}) {
        if (!device.IsFormatSupported(format, storage, FormatType::Optimal)) {
            return false;
        }
    }
    return device.IsFormatSupported(VK_FORMAT_R32_UINT, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT,
                                    FormatType::Optimal) &&
           device.IsFormatSupported(VK_FORMAT_R32G32B32A32_SFLOAT,
                                    VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT, FormatType::Optimal) &&
           device.IsFormatSupported(VK_FORMAT_R16_SNORM,
                                    VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT,
                                    FormatType::Optimal);
}

Fsr3Gpu::Fsr3Gpu(const Device& device_, MemoryAllocator& allocator_)
    : device{device_}, allocator{allocator_} {
    const auto sampler = [&](VkFilter filter, VkSamplerMipmapMode mipmap) {
        return device.GetLogical().CreateSampler(VkSamplerCreateInfo{
            .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .magFilter = filter,
            .minFilter = filter,
            .mipmapMode = mipmap,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .mipLodBias = 0.0f,
            .anisotropyEnable = VK_FALSE,
            .maxAnisotropy = 1.0f,
            .compareEnable = VK_FALSE,
            .compareOp = VK_COMPARE_OP_NEVER,
            .minLod = 0.0f,
            .maxLod = VK_LOD_CLAMP_NONE,
            .borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK,
            .unnormalizedCoordinates = VK_FALSE,
        });
    };
    point_sampler = sampler(VK_FILTER_NEAREST, VK_SAMPLER_MIPMAP_MODE_NEAREST);
    linear_sampler = sampler(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR);
}

Fsr3Gpu::~Fsr3Gpu() = default;

void Fsr3Gpu::EnsureProfile(Profile profile) {
    auto& passes = profile_passes[static_cast<size_t>(profile)];
    if (!passes.empty()) {
        return;
    }
    const std::array<VkSampler, 2> samplers{*point_sampler, *linear_sampler};
    const bool quads = device.IsSubgroupFeatureSupported(VK_SUBGROUP_FEATURE_QUAD_BIT) &&
                       (device.GetSubgroupSupportedStages() & VK_SHADER_STAGE_COMPUTE_BIT) != 0;
    const auto pass = [&](std::span<const Kind> kinds, std::span<const u32> code) {
        return std::make_unique<Pass>(device, kinds, code, samplers);
    };
    passes.resize(PassCount);
    if (profile == Profile::LdrStandardDepth) {
        passes[PassPrepareInputs] = pass(PREPARE_INPUTS, FSR3_UPSCALER_PREPARE_INPUTS_LDR_COMP_SPV);
        passes[PassLumaPyramid] = pass(
            LUMA_PYRAMID, quads ? std::span<const u32>(FSR3_UPSCALER_LUMA_PYRAMID_LDR_COMP_SPV)
                                : std::span<const u32>(FSR3_UPSCALER_LUMA_PYRAMID_NOWAVE_LDR_COMP_SPV));
        passes[PassShadingChangePyramid] = pass(
            SHADING_CHANGE_PYRAMID,
            quads ? std::span<const u32>(FSR3_UPSCALER_SHADING_CHANGE_PYRAMID_LDR_COMP_SPV)
                  : std::span<const u32>(FSR3_UPSCALER_SHADING_CHANGE_PYRAMID_NOWAVE_LDR_COMP_SPV));
        passes[PassShadingChange] = pass(SHADING_CHANGE, FSR3_UPSCALER_SHADING_CHANGE_LDR_COMP_SPV);
        passes[PassPrepareReactivity] =
            pass(PREPARE_REACTIVITY, FSR3_UPSCALER_PREPARE_REACTIVITY_LDR_COMP_SPV);
        passes[PassLumaInstability] =
            pass(LUMA_INSTABILITY, FSR3_UPSCALER_LUMA_INSTABILITY_LDR_COMP_SPV);
        passes[PassAccumulate] = pass(ACCUMULATE, FSR3_UPSCALER_ACCUMULATE_LDR_COMP_SPV);
        passes[PassAccumulateSharpen] =
            pass(ACCUMULATE, FSR3_UPSCALER_ACCUMULATE_SHARPEN_LDR_COMP_SPV);
        passes[PassRcas] = pass(RCAS, FSR3_UPSCALER_RCAS_LDR_COMP_SPV);
        return;
    }
    passes[PassPrepareInputs] = pass(PREPARE_INPUTS, FSR3_UPSCALER_PREPARE_INPUTS_COMP_SPV);
    passes[PassLumaPyramid] =
        pass(LUMA_PYRAMID, quads ? std::span<const u32>(FSR3_UPSCALER_LUMA_PYRAMID_COMP_SPV)
                                 : std::span<const u32>(FSR3_UPSCALER_LUMA_PYRAMID_NOWAVE_COMP_SPV));
    passes[PassShadingChangePyramid] = pass(
        SHADING_CHANGE_PYRAMID,
        quads ? std::span<const u32>(FSR3_UPSCALER_SHADING_CHANGE_PYRAMID_COMP_SPV)
              : std::span<const u32>(FSR3_UPSCALER_SHADING_CHANGE_PYRAMID_NOWAVE_COMP_SPV));
    passes[PassShadingChange] = pass(SHADING_CHANGE, FSR3_UPSCALER_SHADING_CHANGE_COMP_SPV);
    passes[PassPrepareReactivity] =
        pass(PREPARE_REACTIVITY, FSR3_UPSCALER_PREPARE_REACTIVITY_COMP_SPV);
    passes[PassLumaInstability] = pass(LUMA_INSTABILITY, FSR3_UPSCALER_LUMA_INSTABILITY_COMP_SPV);
    passes[PassAccumulate] = pass(ACCUMULATE, FSR3_UPSCALER_ACCUMULATE_COMP_SPV);
    passes[PassAccumulateSharpen] = pass(ACCUMULATE, FSR3_UPSCALER_ACCUMULATE_SHARPEN_COMP_SPV);
    passes[PassRcas] = pass(RCAS, FSR3_UPSCALER_RCAS_COMP_SPV);
}

std::shared_ptr<Fsr3Gpu::Resources> Fsr3Gpu::CreateResources(VkExtent2D render_capacity,
                                                             VkExtent2D upscale_extent) const {
    auto res = std::make_shared<Resources>();
    const u32 rw = render_capacity.width;
    const u32 rh = render_capacity.height;
    const u32 uw = upscale_extent.width;
    const u32 uh = upscale_extent.height;
    for (size_t i = 0; i < 2; ++i) {
        res->accumulation[i] = MakeTexture(device, allocator, VK_FORMAT_R8_UNORM, rw, rh);
        res->luma[i] = MakeTexture(device, allocator, VK_FORMAT_R16_SFLOAT, rw, rh);
        res->luma_history[i] = MakeTexture(device, allocator, VK_FORMAT_R8G8B8A8_UNORM, rw, rh);
        res->internal_upscaled[i] =
            MakeTexture(device, allocator, VK_FORMAT_R16G16B16A16_SFLOAT, uw, uh);
    }
    res->farthest_depth = MakeTexture(device, allocator, VK_FORMAT_R16_SFLOAT, rw, rh);
    res->shading_change = MakeTexture(device, allocator, VK_FORMAT_R8_UNORM, rw / 2, rh / 2);
    res->new_locks = MakeTexture(device, allocator, VK_FORMAT_R8_UNORM, uw, uh);
    const u32 half_max = (std::max)((std::max)(rw / 2, rh / 2), 1u);
    const u32 spd_levels =
        static_cast<u32>(std::floor(std::log2(static_cast<f32>(half_max)))) + 1;
    res->spd_mips = MakeTexture(device, allocator, VK_FORMAT_R16G16_SFLOAT, rw / 2, rh / 2,
                                (std::max)(spd_levels, SPD_STORED_MIPS));
    res->farthest_depth_mip1 = MakeTexture(device, allocator, VK_FORMAT_R16_SFLOAT, rw / 2, rh / 2);
    res->dilated_motion_vectors = MakeTexture(device, allocator, VK_FORMAT_R16G16_SFLOAT, rw, rh);
    res->dilated_depth = MakeTexture(device, allocator, VK_FORMAT_R32_SFLOAT, rw, rh);
    res->previous_nearest_depth = MakeTexture(device, allocator, VK_FORMAT_R32_UINT, rw, rh);
    res->dilated_reactive_masks = MakeTexture(device, allocator, VK_FORMAT_R8G8B8A8_UNORM, rw, rh);
    res->frame_info = MakeTexture(device, allocator, VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1);
    res->spd_atomic = MakeTexture(device, allocator, VK_FORMAT_R32_UINT, 1, 1);
    res->lanczos_lut = MakeTexture(device, allocator, VK_FORMAT_R16_SNORM, 128, 1);
    res->default_reactive = MakeTexture(device, allocator, VK_FORMAT_R8_UNORM, 1, 1);
    res->unit_exposure = MakeTexture(device, allocator, VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1);
    res->output = MakeTexture(device, allocator, VK_FORMAT_R16G16B16A16_SFLOAT, uw, uh, 1,
                              VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    return res;
}

VkImage Fsr3Gpu::Record(vk::CommandBuffer cmd, Profile profile, Viewport& viewport,
                        const Inputs& in, std::vector<std::shared_ptr<void>>& keepalive) {
    if (in.render_size.width < 2 || in.render_size.height < 2 || in.upscale_size.width < 2 ||
        in.upscale_size.height < 2 || in.color == VK_NULL_HANDLE || in.depth == VK_NULL_HANDLE ||
        in.motion_vectors == VK_NULL_HANDLE) {
        return VK_NULL_HANDLE;
    }
    EnsureProfile(profile);
    const auto& passes = profile_passes[static_cast<size_t>(profile)];

    const bool recreate = !viewport.resources || viewport.profile != profile ||
                          in.render_size.width > viewport.render_capacity.width ||
                          in.render_size.height > viewport.render_capacity.height ||
                          in.upscale_size.width != viewport.upscale_extent.width ||
                          in.upscale_size.height != viewport.upscale_extent.height;
    if (recreate) {
        const VkExtent2D capacity{
            (std::max)(in.render_size.width, in.upscale_size.width),
            (std::max)(in.render_size.height, in.upscale_size.height),
        };
        viewport.resources = CreateResources(capacity, in.upscale_size);
        viewport.profile = profile;
        viewport.render_capacity = capacity;
        viewport.upscale_extent = in.upscale_size;
        viewport.first_execution = true;
        viewport.frame_parity = 0;
        LOG_INFO(Render_Vulkan, "[nvn] FSR 3.1 upscaler ({}): {}x{} -> {}x{}",
                 profile == Profile::LdrStandardDepth ? "LDR standard depth" : "HDR reversed depth",
                 in.render_size.width, in.render_size.height, in.upscale_size.width,
                 in.upscale_size.height);
    }
    const std::shared_ptr<Resources> res = viewport.resources;
    keepalive.push_back(res);

    const bool first = viewport.first_execution;
    const bool reset = in.reset || first;
    viewport.first_execution = false;

    const s32 rw = static_cast<s32>(in.render_size.width);
    const s32 rh = static_cast<s32>(in.render_size.height);
    const s32 uw = static_cast<s32>(in.upscale_size.width);
    const s32 uh = static_cast<s32>(in.upscale_size.height);

    Constants constants{};
    constants.render_size = {rw, rh};
    constants.previous_render_size = first ? constants.render_size : viewport.previous_render_size;
    constants.upscale_size = {uw, uh};
    constants.previous_upscale_size =
        first ? constants.upscale_size : viewport.previous_upscale_size;
    constants.max_render_size = {static_cast<s32>(viewport.render_capacity.width),
                                 static_cast<s32>(viewport.render_capacity.height)};
    constants.max_upscale_size = constants.upscale_size;
    {
        const f32 near_plane = CAMERA_NEAR;
        const f32 fov = CAMERA_FOV;
        const f32 aspect = static_cast<f32>(rw) / static_cast<f32>(rh);
        const f32 cot_half_fov = std::cos(0.5f * fov) / std::sin(0.5f * fov);
        constants.device_to_view_depth = {-1.0f * (0.0f + FLT_EPSILON), near_plane,
                                          1.0f / (cot_half_fov / aspect), 1.0f / cot_half_fov};
        if (profile == Profile::LdrStandardDepth) {
            constexpr f32 far_plane = 25000.0f;
            constants.device_to_view_depth[0] = far_plane / (far_plane - near_plane);
            constants.device_to_view_depth[1] = -far_plane * near_plane / (far_plane - near_plane);
        }
        constants.tan_half_fov = std::tan(std::atan(std::tan(fov * 0.5f) * aspect));
    }
    constants.jitter = in.jitter;
    constants.previous_jitter = first ? in.jitter : viewport.previous_jitter;
    constants.motion_vector_scale = in.motion_vector_uv_scale;
    constants.downscale_factor = {static_cast<f32>(rw) / static_cast<f32>(uw),
                                  static_cast<f32>(rh) / static_cast<f32>(uh)};
    constants.motion_vector_jitter_cancellation = {0.0f, 0.0f};
    const s32 phase_count = JitterPhaseCount(in.render_size.width, in.upscale_size.width);
    if (reset || viewport.jitter_phase_count == 0.0f) {
        viewport.jitter_phase_count = static_cast<f32>(phase_count);
    } else if (static_cast<f32>(phase_count) > viewport.jitter_phase_count) {
        viewport.jitter_phase_count += 1.0f;
    } else if (static_cast<f32>(phase_count) < viewport.jitter_phase_count) {
        viewport.jitter_phase_count -= 1.0f;
    }
    constants.jitter_phase_count = viewport.jitter_phase_count;
    constants.delta_time = std::clamp(in.frame_time_ms / 1000.0f, 0.0f, 1.0f);
    constants.delta_pre_exposure = 1.0f;
    constants.view_space_to_meters = 1.0f;
    viewport.frame_index = reset ? 0.0f : viewport.frame_index + 1.0f;
    constants.frame_index = viewport.frame_index;
    constants.velocity_factor = 1.0f;
    constants.reactiveness_scale = 1.0f;
    constants.shading_change_scale = 1.0f;
    constants.accumulation_added_per_frame = 1.0f / 3.0f;
    constants.min_disocclusion_accumulation = -1.0f / 3.0f;
    viewport.previous_render_size = constants.render_size;
    viewport.previous_upscale_size = constants.upscale_size;
    viewport.previous_jitter = in.jitter;

    const u32 spd_groups_x = (in.render_size.width - 1) / 64 + 1;
    const u32 spd_groups_y = (in.render_size.height - 1) / 64 + 1;
    const SpdConstants spd{
        .mips = static_cast<u32>((std::min)(
            std::floor(std::log2(static_cast<f32>(
                (std::max)(in.render_size.width, in.render_size.height)))),
            12.0f)),
        .num_work_groups = spd_groups_x * spd_groups_y,
        .work_group_offset = {0, 0},
        .render_size = {in.render_size.width, in.render_size.height},
    };
    RcasConstants rcas{};
    FSR::FsrRcasCon(rcas.config.data(), 2.0f - 2.0f * std::clamp(in.sharpness, 0.0f, 1.0f));

    const VkDeviceSize alignment = (std::max<VkDeviceSize>)(device.GetUniformBufferAlignment(), 16);
    const VkDeviceSize slot = Common::AlignUp(VkDeviceSize{sizeof(Constants)}, alignment);
    const VkDeviceSize spd_slot = Common::AlignUp(VkDeviceSize{sizeof(SpdConstants)}, alignment);
    const VkDeviceSize rcas_slot = Common::AlignUp(VkDeviceSize{sizeof(RcasConstants)}, alignment);
    constexpr VkDeviceSize LUT_BYTES = 128 * sizeof(s16);
    const VkDeviceSize lut_offset = Common::AlignUp(slot + spd_slot + rcas_slot, VkDeviceSize{16});
    const VkDeviceSize upload_size = first ? lut_offset + LUT_BYTES : slot + spd_slot + rcas_slot;

    auto dispatch = std::make_shared<DispatchKeepalive>();
    dispatch->upload = allocator.CreateBuffer(
        VkBufferCreateInfo{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .size = upload_size,
            .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .queueFamilyIndexCount = 0,
            .pQueueFamilyIndices = nullptr,
        },
        MemoryUsage::Upload, AllocationKind::Staging);
    u8* const mapped = dispatch->upload.Mapped().data();
    std::memcpy(mapped, &constants, sizeof(constants));
    std::memcpy(mapped + slot, &spd, sizeof(spd));
    std::memcpy(mapped + slot + spd_slot, &rcas, sizeof(rcas));
    if (first) {
        std::array<s16, 128> weights{};
        for (size_t i = 0; i < weights.size(); ++i) {
            const f32 x = 2.0f * static_cast<f32>(i) / static_cast<f32>(weights.size() - 1);
            const f32 pi_x = std::numbers::pi_v<f32> * x;
            const f32 y = std::abs(x) < FLT_EPSILON
                              ? 1.0f
                              : (std::sin(pi_x) / pi_x) * (std::sin(0.5f * pi_x) / (0.5f * pi_x));
            weights[i] = static_cast<s16>(std::round(y * 32767.0f));
        }
        std::memcpy(mapped + lut_offset, weights.data(), sizeof(weights));
    }
    dispatch->upload.Flush();

    const VkBuffer ubo_handle = *dispatch->upload;
    const Resource cb_fsr{.buffer = ubo_handle, .offset = 0, .size = slot};
    const Resource cb_spd{.buffer = ubo_handle, .offset = slot, .size = spd_slot};
    const Resource cb_rcas{.buffer = ubo_handle, .offset = slot + spd_slot, .size = rcas_slot};

    const u32 num_dispatches = in.sharpen ? 8u : 7u;
    const std::array<VkDescriptorPoolSize, 4> pool_sizes{{
        {.type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .descriptorCount = 40},
        {.type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 36},
        {.type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .descriptorCount = 14},
        {.type = VK_DESCRIPTOR_TYPE_SAMPLER, .descriptorCount = 16},
    }};
    const vk::Device& logical = device.GetLogical();
    dispatch->pool = logical.CreateDescriptorPool({
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .maxSets = num_dispatches,
        .poolSizeCount = static_cast<u32>(pool_sizes.size()),
        .pPoolSizes = pool_sizes.data(),
    });
    const PassId accum_pass = in.sharpen ? PassAccumulateSharpen : PassAccumulate;
    std::array<VkDescriptorSetLayout, 8> set_layouts{
        *passes[PassPrepareInputs]->set_layout,
        *passes[PassLumaPyramid]->set_layout,
        *passes[PassShadingChangePyramid]->set_layout,
        *passes[PassShadingChange]->set_layout,
        *passes[PassPrepareReactivity]->set_layout,
        *passes[PassLumaInstability]->set_layout,
        *passes[accum_pass]->set_layout,
        *passes[PassRcas]->set_layout,
    };
    dispatch->sets = dispatch->pool.Allocate({
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .pNext = nullptr,
        .descriptorPool = *dispatch->pool,
        .descriptorSetCount = num_dispatches,
        .pSetLayouts = set_layouts.data(),
    });
    keepalive.push_back(dispatch);

    const size_t p = viewport.frame_parity;
    const size_t q = p ^ 1;
    std::vector<VkImage> clear_zero{*res->previous_nearest_depth.image, *res->spd_atomic.image,
                                    *res->spd_mips.image};
    std::vector<VkImage> clear_frame_info;
    if (reset) {
        clear_zero.push_back(*res->accumulation[p].image);
        clear_frame_info.push_back(*res->frame_info.image);
    }
    std::vector<VkImage> initialize;
    if (first) {
        for (const auto* textures :
             {&res->accumulation, &res->luma, &res->luma_history, &res->internal_upscaled}) {
            for (const Texture& texture : *textures) {
                initialize.push_back(*texture.image);
            }
        }
        for (const Texture* texture :
             {&res->farthest_depth, &res->shading_change, &res->new_locks, &res->spd_mips,
              &res->farthest_depth_mip1, &res->dilated_motion_vectors, &res->dilated_depth,
              &res->previous_nearest_depth, &res->dilated_reactive_masks, &res->frame_info,
              &res->spd_atomic, &res->lanczos_lut, &res->default_reactive, &res->unit_exposure,
              &res->output}) {
            initialize.push_back(*texture->image);
        }
        clear_zero = initialize;
        std::erase(clear_zero, *res->lanczos_lut.image);
        std::erase(clear_zero, *res->frame_info.image);
        clear_frame_info = {*res->frame_info.image};
    }
    std::erase(clear_zero, *res->previous_nearest_depth.image);
    std::erase(clear_zero, *res->unit_exposure.image);

    cmd.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                        VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                        MemoryBarrier(VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                          VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                                          VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                                      VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                                          VK_ACCESS_TRANSFER_WRITE_BIT));
    if (!initialize.empty()) {
        std::vector<VkImageMemoryBarrier> barriers;
        barriers.reserve(initialize.size());
        for (const VkImage image : initialize) {
            barriers.push_back(VkImageMemoryBarrier{
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                .pNext = nullptr,
                .srcAccessMask = 0,
                .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = image,
                .subresourceRange = ALL_LEVELS,
            });
        }
        cmd.PipelineBarrier(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                            {}, {}, barriers);
    }
    if (first) {
        const VkBufferImageCopy copy{
            .bufferOffset = lut_offset,
            .bufferRowLength = 0,
            .bufferImageHeight = 0,
            .imageSubresource{
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .mipLevel = 0,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
            .imageOffset{0, 0, 0},
            .imageExtent{128, 1, 1},
        };
        cmd.CopyBufferToImage(ubo_handle, *res->lanczos_lut.image, VK_IMAGE_LAYOUT_GENERAL, copy);
    }
    for (const VkImage image : clear_zero) {
        cmd.ClearColorImage(image, VK_IMAGE_LAYOUT_GENERAL, VkClearColorValue{}, ALL_LEVELS);
    }
    VkClearColorValue depth_value{};
    const f32 farthest_value = profile == Profile::LdrStandardDepth ? 1.0f : 0.0f;
    depth_value.uint32[0] = std::bit_cast<u32>(farthest_value);
    cmd.ClearColorImage(*res->previous_nearest_depth.image, VK_IMAGE_LAYOUT_GENERAL, depth_value,
                        ALL_LEVELS);
    if (first) {
        VkClearColorValue exposure_value{};
        exposure_value.float32[0] = 1.0f;
        cmd.ClearColorImage(*res->unit_exposure.image, VK_IMAGE_LAYOUT_GENERAL, exposure_value,
                            ALL_LEVELS);
    }
    for (const VkImage image : clear_frame_info) {
        VkClearColorValue value{};
        value.float32[0] = -1.0f;
        value.float32[1] = 1.0f;
        cmd.ClearColorImage(image, VK_IMAGE_LAYOUT_GENERAL, value, ALL_LEVELS);
    }
    cmd.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                        MemoryBarrier(VK_ACCESS_TRANSFER_WRITE_BIT,
                                      VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT));

    const auto tex = [](const Texture& texture) { return Resource{.view = *texture.view}; };
    const auto mip = [&](u32 level) {
        return Resource{.view = *res->spd_mips.levels[(std::min)(
                            level, static_cast<u32>(res->spd_mips.levels.size() - 1))]};
    };
    const Resource color{.view = in.color};
    const Resource depth{.view = in.depth};
    const Resource motion{.view = in.motion_vectors};
    const Resource exposure =
        tex(profile == Profile::LdrStandardDepth ? res->unit_exposure : res->frame_info);
    const Resource current_luma = tex(res->luma[p]);
    const auto groups = [](s32 size, u32 tile) {
        return Common::DivCeil(static_cast<u32>(size), tile);
    };

    const auto run_pass = [&](u32 set_index, PassId pass_id, std::span<const Resource> bindings,
                              u32 groups_x, u32 groups_y) {
        const Pass& pass = *passes[pass_id];
        const VkDescriptorSet set = dispatch->sets[set_index];
        std::array<VkDescriptorImageInfo, 16> image_infos{};
        std::array<VkDescriptorBufferInfo, 4> buffer_infos{};
        std::array<VkWriteDescriptorSet, 16> writes{};
        u32 img_n = 0;
        u32 buf_n = 0;
        for (u32 b = 0; b < bindings.size(); ++b) {
            const Resource& r = bindings[b];
            VkWriteDescriptorSet& w = writes[b];
            w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet = set;
            w.dstBinding = b;
            w.descriptorCount = 1;
            switch (pass.kinds[b]) {
            case Kind::Texture:
                image_infos[img_n] = {
                    .sampler = VK_NULL_HANDLE,
                    .imageView = r.view,
                    .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
                };
                w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
                w.pImageInfo = &image_infos[img_n++];
                break;
            case Kind::Image:
                image_infos[img_n] = {
                    .sampler = VK_NULL_HANDLE,
                    .imageView = r.view,
                    .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
                };
                w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
                w.pImageInfo = &image_infos[img_n++];
                break;
            case Kind::Uniform:
                buffer_infos[buf_n] = {
                    .buffer = r.buffer,
                    .offset = r.offset,
                    .range = r.size,
                };
                w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
                w.pBufferInfo = &buffer_infos[buf_n++];
                break;
            }
        }
        logical.UpdateDescriptorSets(std::span<const VkWriteDescriptorSet>(writes.data(),
                                                                           bindings.size()),
                                     {});
        cmd.BindPipeline(VK_PIPELINE_BIND_POINT_COMPUTE, *pass.pipeline);
        cmd.BindDescriptorSets(VK_PIPELINE_BIND_POINT_COMPUTE, *pass.pipeline_layout, 0, set, {});
        cmd.Dispatch(groups_x, groups_y, 1);
        cmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                            MemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT,
                                          VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT));
    };

    run_pass(0, PassPrepareInputs,
             std::array{motion, depth, color, tex(res->dilated_motion_vectors),
                        tex(res->dilated_depth), tex(res->previous_nearest_depth),
                        tex(res->farthest_depth), current_luma, cb_fsr},
             groups(rw, 8), groups(rh, 8));
    run_pass(1, PassLumaPyramid,
             std::array{current_luma, tex(res->farthest_depth), tex(res->spd_atomic),
                        tex(res->frame_info), mip(0), mip(1), mip(2), mip(3), mip(4), mip(5),
                        tex(res->farthest_depth_mip1), cb_fsr, cb_spd},
             spd_groups_x, spd_groups_y);
    run_pass(2, PassShadingChangePyramid,
             std::array{current_luma, tex(res->luma[q]), tex(res->dilated_motion_vectors),
                        exposure, tex(res->spd_atomic), mip(0), mip(1), mip(2), mip(3), mip(4),
                        mip(5), cb_fsr, cb_spd},
             spd_groups_x, spd_groups_y);
    run_pass(3, PassShadingChange, std::array{tex(res->spd_mips), tex(res->shading_change), cb_fsr},
             groups(rw / 2, 8), groups(rh / 2, 8));
    run_pass(4, PassPrepareReactivity,
             std::array{tex(res->previous_nearest_depth), tex(res->dilated_motion_vectors),
                        tex(res->dilated_depth), tex(res->default_reactive),
                        tex(res->default_reactive), tex(res->accumulation[p]),
                        tex(res->shading_change), current_luma, exposure,
                        tex(res->dilated_reactive_masks), tex(res->new_locks),
                        tex(res->accumulation[q]), cb_fsr},
             groups(rw, 8), groups(rh, 8));
    run_pass(5, PassLumaInstability,
             std::array{exposure, tex(res->dilated_reactive_masks),
                        tex(res->dilated_motion_vectors), tex(res->frame_info),
                        tex(res->luma_history[p]), tex(res->farthest_depth_mip1), current_luma,
                        tex(res->luma_history[q]), tex(res->farthest_depth), cb_fsr},
             groups(rw, 8), groups(rh, 8));
    run_pass(6, accum_pass,
             std::array{exposure, tex(res->dilated_reactive_masks),
                        tex(res->dilated_motion_vectors), tex(res->internal_upscaled[p]),
                        tex(res->lanczos_lut), tex(res->farthest_depth_mip1), current_luma,
                        tex(res->farthest_depth), color, tex(res->internal_upscaled[q]),
                        tex(res->output), tex(res->new_locks), cb_fsr},
             groups(uw, 8), groups(uh, 8));
    if (in.sharpen) {
        run_pass(7, PassRcas,
                 std::array{exposure, tex(res->internal_upscaled[q]), tex(res->output), cb_fsr,
                            cb_rcas},
                 groups(uw, 16), groups(uh, 16));
    }
    cmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                        MemoryBarrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT));
    viewport.frame_parity = q;
    return *res->output.image;
}

}
