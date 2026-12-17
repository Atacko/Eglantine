// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>

#include "common/common_types.h"
#include "video_core/renderer_vulkan/vk_compute_pass.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {

class MemoryAllocator;

class CameraMotionPass final : public ComputePass {
public:
    static constexpr VkFormat FORMAT = VK_FORMAT_R16G16_SFLOAT;

    explicit CameraMotionPass(const Device& device, Scheduler& scheduler,
                              DescriptorPool& descriptor_pool,
                              ComputePassDescriptorQueue& descriptor_queue,
                              MemoryAllocator& memory_allocator);
    ~CameraMotionPass();

    void Record(VkImageView depth, VkExtent2D size, const std::array<f32, 16>& reprojection);

    [[nodiscard]] VkImage Image() const noexcept {
        return *image;
    }
    [[nodiscard]] VkImageView View() const noexcept {
        return *view;
    }

private:
    void CreateImage(VkExtent2D size);

    Scheduler& scheduler;
    ComputePassDescriptorQueue& descriptor_queue;
    MemoryAllocator& memory_allocator;
    vk::Sampler sampler;
    vk::Image image;
    vk::ImageView view;
    VkExtent2D extent{};
};

}
