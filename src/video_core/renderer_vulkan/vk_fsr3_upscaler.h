// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <memory>
#include <vector>

#include "common/common_types.h"
#include "video_core/renderer_vulkan/vk_update_descriptor.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {

class DescriptorPool;
class Device;
class MemoryAllocator;
class Scheduler;
class StagingBufferPool;

class Fsr3Upscaler {
public:
    enum class Profile {
        HdrReversedDepth,
        LdrStandardDepth,
    };
    struct Inputs {
        VkImageView color;
        VkImageView depth;
        VkImageView motion_vectors;
        VkExtent2D render_size;
        VkExtent2D upscale_size;
        std::array<f32, 2> jitter;
        std::array<f32, 2> motion_vector_scale;
        f32 frame_time_ms;
        bool reset;
        bool sharpen;
        f32 sharpness;
    };

    explicit Fsr3Upscaler(const Device& device, Scheduler& scheduler,
                          MemoryAllocator& memory_allocator, StagingBufferPool& staging_buffer_pool,
                          DescriptorPool& descriptor_pool,
                          ComputePassDescriptorQueue& descriptor_queue,
                          Profile profile = Profile::HdrReversedDepth);
    ~Fsr3Upscaler();

    [[nodiscard]] static bool IsSupported(const Device& device);

    void Upscale(const Inputs& inputs);

    [[nodiscard]] VkImage OutputImage() const noexcept;
    [[nodiscard]] VkImageView OutputView() const noexcept;

    [[nodiscard]] VkSampler PointSampler() const noexcept {
        return *point_sampler;
    }

private:
    class Pass;

    struct Texture {
        vk::Image image;
        vk::ImageView view;
        std::vector<vk::ImageView> levels;
    };

    void CreateResources(VkExtent2D render_size, VkExtent2D upscale_size);
    Texture CreateTexture(VkFormat format, u32 width, u32 height, u32 levels = 1);

    const Device& device;
    Scheduler& scheduler;
    MemoryAllocator& memory_allocator;
    StagingBufferPool& staging_buffer_pool;
    ComputePassDescriptorQueue& descriptor_queue;
    const Profile profile;

    vk::Sampler point_sampler;
    vk::Sampler linear_sampler;
    std::vector<std::unique_ptr<Pass>> passes;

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

    VkExtent2D render_extent{};
    VkExtent2D render_capacity{};
    VkExtent2D upscale_extent{};
    std::array<s32, 2> previous_render_size{};
    std::array<s32, 2> previous_upscale_size{};
    std::array<f32, 2> previous_jitter{};
    f32 jitter_phase_count{};
    f32 frame_index{};
    u32 frame_parity{};
    bool first_execution{true};
};

}
