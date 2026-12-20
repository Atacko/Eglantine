// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2019 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <vector>

#include "common/common_types.h"
#include "video_core/renderer_vulkan/present/present_semaphore_ticks.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Layout {
struct FramebufferLayout;
}

namespace Vulkan {

class Device;
class Scheduler;

class Swapchain {
public:
    explicit Swapchain(
        VkSurfaceKHR_T* surface,
        const Device& device,
        Scheduler& scheduler,
        const Layout::FramebufferLayout& layout);
    ~Swapchain();

    [[nodiscard]] VkResult TryCreate(
        VkSurfaceKHR_T* surface,
        u32 width,
        u32 height);

    [[nodiscard]] VkResult Retire();

    [[nodiscard]] VkResult AcquireNextImage(bool may_flush = true, bool renderer_paced = true);

    [[nodiscard]] VkSemaphore PresentTimeline() const {
        return *present_timeline;
    }

    [[nodiscard]] u64 NextPresentTimelineValue() const {
        return present_semaphore_ticks.Next();
    }

    void MarkPresentTimelineSubmitted() {
        present_semaphore_ticks.Submitted(frame_index);
    }

    [[nodiscard]] VkResult Present(VkSemaphore render_semaphore);

    bool NeedsRecreation() const {
        return IsOutDated() || IsSubOptimal() || NeedsPresentModeUpdate();
    }

    bool IsOutDated() const {
        return is_outdated;
    }

    bool IsSubOptimal() const {
        return is_suboptimal;
    }

    VkExtent2D GetSize() const {
        return extent;
    }

    std::size_t GetImageCount() const {
        return image_count;
    }

    std::size_t GetImageIndex() const {
        return image_index;
    }

    std::size_t GetFrameIndex() const {
        return frame_index;
    }

    VkImage GetImageIndex(std::size_t index) const {
        return images[index];
    }

    VkImage CurrentImage() const {
        return images[image_index];
    }

    VkFormat GetImageViewFormat() const {
        return image_view_format;
    }

    VkFormat GetImageFormat() const {
        return surface_format.format;
    }

    VkSemaphore CurrentPresentSemaphore() const {
        return *present_semaphores[frame_index];
    }

    VkSemaphore CurrentRenderSemaphore() const {
        return *render_semaphores[image_index];
    }

    u32 GetWidth() const {
        return width;
    }

    u32 GetHeight() const {
        return height;
    }

    VkExtent2D GetExtent() const {
        return extent;
    }

private:
    [[nodiscard]] VkResult WaitForRendererTick(u64 tick, bool may_flush);
    [[nodiscard]] VkResult CreateSwapchain(const VkSurfaceCapabilitiesKHR& capabilities);
    [[nodiscard]] VkResult CreateSemaphores();

    void Destroy();

    bool NeedsPresentModeUpdate() const;

    VkSurfaceKHR_T* surface;

    const Device& device;
    Scheduler& scheduler;

    vk::SwapchainKHR swapchain;

    std::size_t image_count{};
    std::vector<VkImage> images;
    std::vector<u64> resource_ticks;
    std::vector<vk::Semaphore> present_semaphores;
    std::vector<vk::Semaphore> render_semaphores;
    vk::Semaphore present_timeline;
    PresentSemaphoreTicks present_semaphore_ticks;

    u32 width;
    u32 height;

    u32 image_index{};
    u32 frame_index{};

    VkFormat image_view_format{};
    VkExtent2D extent{};
    VkPresentModeKHR present_mode{};
    VkSurfaceFormatKHR surface_format{};
    bool has_imm{false};
    bool has_mailbox{false};
    bool has_fifo_relaxed{false};

    bool is_outdated{};
    bool is_suboptimal{};
};

}
