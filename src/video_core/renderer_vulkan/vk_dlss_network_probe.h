// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <optional>

#include "common/common_types.h"
#include "video_core/game_dlss_status.h"
#include "video_core/renderer_vulkan/vk_compute_pass.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {

class MemoryAllocator;

class DlssNetworkProbe final : public ComputePass {
public:
    explicit DlssNetworkProbe(const Device& device, Scheduler& scheduler,
                              DescriptorPool& descriptor_pool,
                              ComputePassDescriptorQueue& descriptor_queue,
                              MemoryAllocator& memory_allocator);
    ~DlssNetworkProbe();

    [[nodiscard]] std::optional<VideoCore::GameDlssProbe> Probe(VkImageView input,
                                                                VkImageView output);

    static constexpr u32 GRID_WIDTH = 32;
    static constexpr u32 GRID_HEIGHT = 18;

private:
    static constexpr u32 SLOTS = 4;
    static constexpr VkDeviceSize SLOT_SIZE = GRID_WIDTH * GRID_HEIGHT * 4 * sizeof(f32);

    [[nodiscard]] VideoCore::GameDlssProbe Read(u32 slot) const;

    Scheduler& scheduler;
    ComputePassDescriptorQueue& descriptor_queue;
    vk::Sampler sampler;
    vk::Buffer results;
    std::array<u64, SLOTS> ticks{};
    u32 oldest{};
    u32 next{};
};

}
