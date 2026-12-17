// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <chrono>
#include <span>

#include "common/logging.h"
#include "common/scope_exit.h"
#include "shader_recompiler/bindless_table.h"
#include "video_core/renderer_vulkan/vk_bindless_table.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/vulkan_common/vulkan_device.h"

namespace Vulkan {
namespace {

constexpr std::array<Shader::TextureType, 4> TYPES{
    Shader::TextureType::Color2D,
    Shader::TextureType::ColorArray2D,
    Shader::TextureType::ColorCube,
    Shader::TextureType::ColorArrayCube,
};

constexpr u32 DEPTH_CLASS = Shader::BindlessClass(false, true);

static_assert(TYPES.size() == Device::EMULATED_BINDLESS_TABLE_ARRAYS);

[[nodiscard]] u32 BindingOf(size_t type_index) {
    return Shader::BindlessTextureBinding(TYPES[type_index], DEPTH_CLASS);
}

void Removed(std::span<const u32> before, std::span<const u32> now, std::vector<u32>& out) {
    out.clear();
    std::ranges::set_difference(before, now, std::back_inserter(out));
}

}

EmulatedBindlessTable::EmulatedBindlessTable(const Device& device_,
                                             MemoryAllocator& memory_allocator,
                                             Scheduler& scheduler_)
    : device{device_}, scheduler{scheduler_} {
    try {
        CreateStandIns(memory_allocator);
        CreateSet();
        LOG_INFO(Render_Vulkan,
                 "Emulated bindless table created: depth textures of {} ids, {} samplers",
                 Shader::BINDLESS_TEXTURE_CAPACITY, Shader::BINDLESS_SAMPLER_CAPACITY);
    } catch (const vk::Exception& exception) {
        LOG_ERROR(Render_Vulkan, "Emulated bindless table creation failed: {}", exception.what());
        set = VK_NULL_HANDLE;
    }
}

EmulatedBindlessTable::~EmulatedBindlessTable() = default;

void EmulatedBindlessTable::CreateStandIns(MemoryAllocator& memory_allocator) {
    standin_image = memory_allocator.CreateImage(VkImageCreateInfo{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = nullptr,
        .flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_D32_SFLOAT,
        .extent = {1, 1, 1},
        .mipLevels = 1,
        .arrayLayers = 6,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0,
        .pQueueFamilyIndices = nullptr,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    });
    constexpr std::array<VkImageViewType, NUM_TYPES> view_types{
        VK_IMAGE_VIEW_TYPE_2D,
        VK_IMAGE_VIEW_TYPE_2D_ARRAY,
        VK_IMAGE_VIEW_TYPE_CUBE,
        VK_IMAGE_VIEW_TYPE_CUBE_ARRAY,
    };
    for (size_t index = 0; index < NUM_TYPES; ++index) {
        const bool cube = view_types[index] == VK_IMAGE_VIEW_TYPE_CUBE ||
                          view_types[index] == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
        standin_views[index] = device.GetLogical().CreateImageView(VkImageViewCreateInfo{
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .image = *standin_image,
            .viewType = view_types[index],
            .format = VK_FORMAT_D32_SFLOAT,
            .components = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                           VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY},
            .subresourceRange{
                .aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = cube ? 6u : 1u,
            },
        });
    }
    standin_sampler = device.GetLogical().CreateSampler(VkSamplerCreateInfo{
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .magFilter = VK_FILTER_NEAREST,
        .minFilter = VK_FILTER_NEAREST,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .mipLodBias = 0.0f,
        .anisotropyEnable = VK_FALSE,
        .maxAnisotropy = 1.0f,
        .compareEnable = VK_TRUE,
        .compareOp = VK_COMPARE_OP_ALWAYS,
        .minLod = 0.0f,
        .maxLod = 0.0f,
        .borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE,
        .unnormalizedCoordinates = VK_FALSE,
    });
}

void EmulatedBindlessTable::CreateSet() {
    constexpr VkShaderStageFlags stages = VK_SHADER_STAGE_ALL_GRAPHICS;
    constexpr VkDescriptorBindingFlags update_flags =
        VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT |
        VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT;
    std::array<VkDescriptorSetLayoutBinding, 1 + NUM_TYPES> bindings{};
    std::array<VkDescriptorBindingFlags, 1 + NUM_TYPES> flags{};
    bindings[0] = {
        .binding = Shader::BINDLESS_SAMPLER_BINDING,
        .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER,
        .descriptorCount = Shader::BINDLESS_SAMPLER_CAPACITY,
        .stageFlags = stages,
        .pImmutableSamplers = nullptr,
    };
    for (size_t index = 0; index < NUM_TYPES; ++index) {
        bindings[1 + index] = {
            .binding = BindingOf(index),
            .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
            .descriptorCount = Shader::BINDLESS_TEXTURE_CAPACITY,
            .stageFlags = stages,
            .pImmutableSamplers = nullptr,
        };
    }
    flags.fill(update_flags);
    const VkDescriptorSetLayoutBindingFlagsCreateInfo flags_ci{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO,
        .pNext = nullptr,
        .bindingCount = static_cast<u32>(flags.size()),
        .pBindingFlags = flags.data(),
    };
    layout = device.GetLogical().CreateDescriptorSetLayout({
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .pNext = &flags_ci,
        .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT,
        .bindingCount = static_cast<u32>(bindings.size()),
        .pBindings = bindings.data(),
    });
    const std::array<VkDescriptorPoolSize, 2> sizes{{
        {VK_DESCRIPTOR_TYPE_SAMPLER, Shader::BINDLESS_SAMPLER_CAPACITY},
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, Shader::BINDLESS_TEXTURE_CAPACITY * NUM_TYPES},
    }};
    pool = device.GetLogical().CreateDescriptorPool({
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .pNext = nullptr,
        .flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT,
        .maxSets = 1,
        .poolSizeCount = static_cast<u32>(sizes.size()),
        .pPoolSizes = sizes.data(),
    });
    const VkDescriptorSetLayout layout_handle = *layout;
    const VkDescriptorSetAllocateInfo allocate{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .pNext = nullptr,
        .descriptorPool = *pool,
        .descriptorSetCount = 1,
        .pSetLayouts = &layout_handle,
    };
    VkDescriptorSet allocated{};
    vk::Check(device.GetDispatchLoader().vkAllocateDescriptorSets(*device.GetLogical(), &allocate,
                                                                  &allocated));
    std::vector<VkDescriptorImageInfo> infos(Shader::BINDLESS_TEXTURE_CAPACITY);
    for (size_t index = 0; index < NUM_TYPES; ++index) {
        std::ranges::fill(infos, VkDescriptorImageInfo{VK_NULL_HANDLE, *standin_views[index],
                                                       VK_IMAGE_LAYOUT_GENERAL});
        const VkWriteDescriptorSet write{
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .pNext = nullptr,
            .dstSet = allocated,
            .dstBinding = BindingOf(index),
            .dstArrayElement = 0,
            .descriptorCount = Shader::BINDLESS_TEXTURE_CAPACITY,
            .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
            .pImageInfo = infos.data(),
            .pBufferInfo = nullptr,
            .pTexelBufferView = nullptr,
        };
        device.GetLogical().UpdateDescriptorSets(std::span{&write, 1}, {});
        written_views[index].assign(Shader::BINDLESS_TEXTURE_CAPACITY, *standin_views[index]);
    }
    std::vector<VkDescriptorImageInfo> sampler_infos(
        Shader::BINDLESS_SAMPLER_CAPACITY,
        VkDescriptorImageInfo{*standin_sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED});
    const VkWriteDescriptorSet sampler_write{
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .pNext = nullptr,
        .dstSet = allocated,
        .dstBinding = Shader::BINDLESS_SAMPLER_BINDING,
        .dstArrayElement = 0,
        .descriptorCount = Shader::BINDLESS_SAMPLER_CAPACITY,
        .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER,
        .pImageInfo = sampler_infos.data(),
        .pBufferInfo = nullptr,
        .pTexelBufferView = nullptr,
    };
    device.GetLogical().UpdateDescriptorSets(std::span{&sampler_write, 1}, {});
    written_samplers.assign(Shader::BINDLESS_SAMPLER_CAPACITY, *standin_sampler);
    resolved_entries.assign(Shader::BINDLESS_TEXTURE_CAPACITY, Resolved{});
    set = allocated;
}

void EmulatedBindlessTable::PrepareStandIn() {
    if (standin_ready) {
        return;
    }
    standin_ready = true;
    scheduler.RequestOutsideRenderPassOperationContext();
    scheduler.Record([image = *standin_image](vk::CommandBuffer cmdbuf) {
        const VkImageMemoryBarrier barrier{
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .pNext = nullptr,
            .srcAccessMask = 0,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_GENERAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = image,
            .subresourceRange{
                .aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = 6,
            },
        };
        cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                               VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, 0, barrier);
    });
}

void EmulatedBindlessTable::Sync(TextureCache& texture_cache) {
    if (!IsValid()) {
        return;
    }
    PrepareStandIn();
    const auto begin = std::chrono::steady_clock::now();
    SCOPE_EXIT {
        sync_time += std::chrono::steady_clock::now() - begin;
    };
    const u64 frame = texture_cache.FrameTick();
    if (frame != scanned_frame) {
        scanned_frame = frame;
        if (++scanned_frames == 600) {
            LOG_DEBUG(Render_Vulkan,
                     "Emulated bindless table: {:.3f} ms per frame ({:.3f} scanning, {:.2f} "
                     "resolves), {} depth textures, {} samplers",
                     std::chrono::duration<double, std::milli>(sync_time).count() / 600.0,
                     std::chrono::duration<double, std::milli>(scan_time).count() / 600.0,
                     resolves / 600.0, texture_ids.size(), sampler_ids.size());
            scanned_frames = 0;
            sync_time = {};
            scan_time = {};
            resolves = 0;
        }
        previous_texture_ids.swap(texture_ids);
        previous_sampler_ids.swap(sampler_ids);
        const auto scan_begin = std::chrono::steady_clock::now();
        texture_cache.FindBindlessDepthTextures(Shader::BINDLESS_TEXTURE_CAPACITY - 1,
                                                texture_ids, texture_keys);
        texture_cache.FindBindlessCompareSamplers(Shader::BINDLESS_SAMPLER_CAPACITY - 1,
                                                  sampler_ids);
        scan_time += std::chrono::steady_clock::now() - scan_begin;
        if (texture_cache.GraphicsSamplersLinked() && !warned_linked) {
            warned_linked = true;
            LOG_WARNING(Render_Vulkan, "Emulated bindless table: samplers are bound through the "
                                       "texture header, run-time shadow lookups read as lit");
        }
        resolved_generation = ~0ULL;
    } else if (texture_cache.GraphicsBindingGeneration() == resolved_generation) {
        return;
    }
    ++resolves;
    Resolve(texture_cache);
}

bool EmulatedBindlessTable::StillValid(TextureCache& texture_cache, u32 id,
                                       VideoCommon::ImageViewId view_id) const {
    if (!view_id) {
        return true;
    }
    if (!texture_cache.IsImageViewAlive(view_id)) {
        return false;
    }
    const ImageView& view = texture_cache.GetImageView(view_id);
    for (size_t type_index = 0; type_index < NUM_TYPES; ++type_index) {
        const VkImageView handle = view.Handle(TYPES[type_index]);
        if ((handle != VK_NULL_HANDLE ? handle : *standin_views[type_index]) !=
            written_views[type_index][id]) {
            return false;
        }
    }
    return true;
}

void EmulatedBindlessTable::Resolve(TextureCache& texture_cache) {
    thread_local std::vector<VkDescriptorImageInfo> infos;
    thread_local std::vector<VkWriteDescriptorSet> writes;
    thread_local std::vector<u32> removed;
    infos.clear();
    writes.clear();
    struct Pending {
        u32 binding;
        u32 element;
        VkDescriptorType type;
    };
    thread_local std::vector<Pending> pending;
    pending.clear();

    const auto write_view = [&](size_t type_index, u32 id, VkImageView view) {
        if (written_views[type_index][id] == view) {
            return;
        }
        written_views[type_index][id] = view;
        infos.push_back({VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_GENERAL});
        pending.push_back({BindingOf(type_index), id, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE});
    };
    const auto write_sampler = [&](u32 id, VkSampler sampler) {
        if (written_samplers[id] == sampler) {
            return;
        }
        written_samplers[id] = sampler;
        infos.push_back({sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED});
        pending.push_back({Shader::BINDLESS_SAMPLER_BINDING, id, VK_DESCRIPTOR_TYPE_SAMPLER});
    };

    Removed(previous_texture_ids, texture_ids, removed);
    for (const u32 id : removed) {
        resolved_entries[id] = {};
        for (size_t type_index = 0; type_index < NUM_TYPES; ++type_index) {
            write_view(type_index, id, *standin_views[type_index]);
        }
    }
    Removed(previous_sampler_ids, sampler_ids, removed);
    for (const u32 id : removed) {
        write_sampler(id, *standin_sampler);
    }
    previous_texture_ids = texture_ids;
    previous_sampler_ids = sampler_ids;

    constexpr size_t RETRIES_PER_FRAME = 64;
    if (!texture_ids.empty()) {
        retry_cursor %= texture_ids.size();
        const size_t retries = std::min(RETRIES_PER_FRAME, texture_ids.size());
        for (size_t step = 0; step < retries; ++step) {
            Resolved& resolved = resolved_entries[texture_ids[retry_cursor]];
            if (!resolved.view) {
                resolved.key = 0;
            }
            retry_cursor = (retry_cursor + 1) % texture_ids.size();
        }
    }

    for (int attempt = 0; attempt < 4; ++attempt) {
        bool resolved_any = false;
        for (size_t index = 0; index < texture_ids.size(); ++index) {
            const u32 id = texture_ids[index];
            Resolved& resolved = resolved_entries[id];
            const u64 key = texture_keys[index] | 1;
            if (resolved.key == key && StillValid(texture_cache, id, resolved.view)) {
                continue;
            }
            resolved_any = true;
            resolved.key = key;
            resolved.view = texture_cache.BindlessTextureView(id);
            ImageView* const view = resolved.view &&
                                            resolved.view != VideoCommon::NULL_IMAGE_VIEW_ID
                                        ? &texture_cache.GetImageView(resolved.view)
                                        : nullptr;
            if (!view) {
                resolved.view = {};
            } else {
                LOG_TRACE(Render_Vulkan, "Emulated bindless table: texture {} -> {}x{} format {}",
                          id, view->size.width, view->size.height,
                          static_cast<u32>(view->format));
            }
            for (size_t type_index = 0; type_index < NUM_TYPES; ++type_index) {
                const VkImageView handle = view ? view->Handle(TYPES[type_index]) : VK_NULL_HANDLE;
                write_view(type_index, id,
                           handle != VK_NULL_HANDLE ? handle : *standin_views[type_index]);
            }
        }
        if (!resolved_any) {
            break;
        }
    }
    for (const u32 id : sampler_ids) {
        const VideoCommon::SamplerId sampler_id = texture_cache.BindlessSampler(id);
        const VkSampler handle =
            sampler_id ? texture_cache.GetSampler(sampler_id).Handle() : VK_NULL_HANDLE;
        write_sampler(id, handle != VK_NULL_HANDLE ? handle : *standin_sampler);
    }
    resolved_generation = texture_cache.GraphicsBindingGeneration();

    if (pending.empty()) {
        return;
    }
    writes.reserve(pending.size());
    for (size_t index = 0; index < pending.size(); ++index) {
        writes.push_back(VkWriteDescriptorSet{
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .pNext = nullptr,
            .dstSet = set,
            .dstBinding = pending[index].binding,
            .dstArrayElement = pending[index].element,
            .descriptorCount = 1,
            .descriptorType = pending[index].type,
            .pImageInfo = &infos[index],
            .pBufferInfo = nullptr,
            .pTexelBufferView = nullptr,
        });
    }
    device.GetLogical().UpdateDescriptorSets(writes, {});
}

}
