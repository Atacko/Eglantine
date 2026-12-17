// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <chrono>
#include <vector>

#include "common/common_types.h"
#include "video_core/renderer_vulkan/vk_texture_cache.h"
#include "video_core/vulkan_common/vulkan_memory_allocator.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {

class Device;
class Scheduler;

class EmulatedBindlessTable {
public:
    explicit EmulatedBindlessTable(const Device& device, MemoryAllocator& memory_allocator,
                                   Scheduler& scheduler);
    ~EmulatedBindlessTable();

    EmulatedBindlessTable(const EmulatedBindlessTable&) = delete;
    EmulatedBindlessTable& operator=(const EmulatedBindlessTable&) = delete;

    [[nodiscard]] bool IsValid() const noexcept {
        return set != VK_NULL_HANDLE;
    }

    [[nodiscard]] VkDescriptorSetLayout Layout() const noexcept {
        return *layout;
    }

    [[nodiscard]] VkDescriptorSet Set() const noexcept {
        return set;
    }

    void Sync(TextureCache& texture_cache);

private:
    static constexpr size_t NUM_TYPES = 4;

    void CreateStandIns(MemoryAllocator& memory_allocator);
    void CreateSet();
    void PrepareStandIn();
    void Resolve(TextureCache& texture_cache);
    [[nodiscard]] bool StillValid(TextureCache& texture_cache, u32 id,
                                  VideoCommon::ImageViewId view_id) const;

    const Device& device;
    Scheduler& scheduler;

    vk::DescriptorSetLayout layout;
    vk::DescriptorPool pool;
    VkDescriptorSet set{};

    vk::Image standin_image;
    std::array<vk::ImageView, NUM_TYPES> standin_views;
    vk::Sampler standin_sampler;
    bool standin_ready{};

    std::array<std::vector<VkImageView>, NUM_TYPES> written_views;
    std::vector<VkSampler> written_samplers;

    std::vector<u32> texture_ids;
    std::vector<u32> sampler_ids;
    std::vector<u32> previous_texture_ids;
    std::vector<u32> previous_sampler_ids;
    std::vector<u64> texture_keys;
    struct Resolved {
        u64 key{};
        VideoCommon::ImageViewId view{};
    };
    std::vector<Resolved> resolved_entries;
    size_t retry_cursor{};

    u64 scanned_frame{~0ULL};
    u64 resolved_generation{~0ULL};
    bool warned_linked{};
    u32 scanned_frames{};
    std::chrono::steady_clock::duration sync_time{};
    std::chrono::steady_clock::duration scan_time{};
    u32 resolves{};
};

}
