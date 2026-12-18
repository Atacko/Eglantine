// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <memory>
#include <vector>

#include "common/common_types.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {
class Device;
class MemoryAllocator;
}

namespace Vulkan::Nvn {

class Fsr3Gpu {
public:
    static constexpr u32 PYRAMID_MIPS = 6;

    [[nodiscard]] static constexpr VkExtent2D ImageCapacity(VkExtent2D render,
                                                            VkExtent2D upscale) noexcept {
        return {
            .width = (std::max)(render.width, upscale.width),
            .height = (std::max)(render.height, upscale.height),
        };
    }
    [[nodiscard]] static constexpr u32 PyramidLevels(VkExtent2D capacity) noexcept {
        return static_cast<u32>(
            std::bit_width((std::max)({capacity.width / 2, capacity.height / 2, 1u})));
    }
    [[nodiscard]] static constexpr bool SupportsSize(VkExtent2D render,
                                                     VkExtent2D upscale) noexcept {
        return render.width >= 2 && render.height >= 2 && upscale.width >= 2 &&
               upscale.height >= 2 &&
               PyramidLevels(ImageCapacity(render, upscale)) >= PYRAMID_MIPS;
    }

    enum class Profile : u8 {
        HdrReversedDepth = 0,
        LdrStandardDepth = 1,
    };

    struct Inputs {
        VkImageView color{};
        VkImageView depth{};
        VkImageView motion_vectors{};
        VkExtent2D render_size{};
        VkExtent2D upscale_size{};
        std::array<f32, 2> jitter{};
        std::array<f32, 2> motion_vector_uv_scale{};
        f32 frame_time_ms{};
        bool reset{};
        bool sharpen{};
        f32 sharpness{};
    };

    struct Resources;

    struct Viewport {
        std::shared_ptr<Resources> resources;
        Profile profile{Profile::HdrReversedDepth};
        VkExtent2D render_capacity{};
        VkExtent2D upscale_extent{};
        std::array<s32, 2> previous_render_size{};
        std::array<s32, 2> previous_upscale_size{};
        std::array<f32, 2> previous_jitter{};
        f32 jitter_phase_count{};
        f32 frame_index{};
        u32 frame_parity{};
        bool first_execution{true};
        u32 last_evaluation{};
        std::chrono::steady_clock::time_point last_time{};
        bool has_last_time{};
    };

    [[nodiscard]] static bool Supported(const Device& device);

    explicit Fsr3Gpu(const Device& device, MemoryAllocator& allocator);
    ~Fsr3Gpu();

    [[nodiscard]] VkImage Record(vk::CommandBuffer cmd, Profile profile, Viewport& viewport,
                                 const Inputs& inputs,
                                 std::vector<std::shared_ptr<void>>& keepalive);

private:
    struct Pass;

    void EnsureProfile(Profile profile);
    std::shared_ptr<Resources> CreateResources(VkExtent2D render_capacity,
                                               VkExtent2D upscale_extent) const;

    const Device& device;
    MemoryAllocator& allocator;
    vk::Sampler point_sampler;
    vk::Sampler linear_sampler;
    std::array<std::vector<std::unique_ptr<Pass>>, 2> profile_passes;
};

}
