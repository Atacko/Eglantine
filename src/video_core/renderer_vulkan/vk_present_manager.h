// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <boost/container/deque.hpp>

#include "common/common_types.h"
#include "common/hdr.h"
#include "common/polyfill_thread.h"
#include "video_core/vulkan_common/vulkan_memory_allocator.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Core::Frontend {
class EmuWindow;
}

namespace Vulkan {

class Device;
class Scheduler;
class Swapchain;

struct Frame {
    u32 width;
    u32 height;
    u32 index;
    VkFormat format{VK_FORMAT_UNDEFINED};
    vk::Image image;
    vk::ImageView image_view;
    vk::ImageView storage_view;
    vk::Framebuffer framebuffer;
    vk::CommandBuffer cmdbuf;
    vk::Semaphore render_ready;
    vk::Fence present_done;
    bool storage_capable{};
    Common::Hdr::Encoding source_encoding{Common::Hdr::Encoding::Srgb};
    bool renderer_paced{true};
    std::chrono::steady_clock::time_point light_frame_arrival{};
    bool is_generated{};
    u32 generation_index{};
    u32 generation_count{};
};

class PresentManager {
public:
    PresentManager(const vk::Instance& instance,
                   Core::Frontend::EmuWindow& render_window,
                   const Device& device,
                   MemoryAllocator& memory_allocator,
                   Scheduler& scheduler,
                   Swapchain& swapchain,
                   vk::SurfaceKHR& surface);
    ~PresentManager();

    Frame* GetRenderFrame();

    void EnablePresentThread();
    Frame* TryGetRenderFrame();

    void Present(Frame* frame);

    void PresentSubmitted(Frame* frame);

    void RecreateFrame(Frame* frame, u32 width, u32 height, VkFormat image_view_format,
                       VkRenderPass rd, bool storage);

    void RecreateFrame(Frame* frame, u32 width, u32 height, VkFormat frame_image_format,
                       VkFormat image_view_format, VkRenderPass rd, bool storage,
                       MemoryAllocator* allocator);

    void ReturnFrame(Frame* frame);

    [[nodiscard]] bool NeedsStorage(const Frame* frame, bool required) const;

    void WaitPresent();

    [[nodiscard]] size_t MaxExtraFrames() const;

    [[nodiscard]] bool UsesPresentThread() const noexcept {
        return use_present_thread;
    }

    [[nodiscard]] std::size_t SwapchainImageCount() const { return swapchain_image_count; }
    [[nodiscard]] VkFormat SwapchainImageFormat() const { return swapchain_image_format; }
    [[nodiscard]] VkFormat FrameFormat() const { return swapchain_image_format; }

private:
    void PresentThread(std::stop_token token);

    void CopyToSwapchain(Frame* frame);

    void SubmitToSwapchain(Frame* frame);

    [[nodiscard]] VkResult RecreateSwapchain(Frame* frame);

    void DiscardFrame(Frame* frame);

    void CheckPresentationResult(VkResult result, const char* operation, const Frame& frame);

    void SetImageCount();

private:
    const vk::Instance& instance;
    Core::Frontend::EmuWindow& render_window;
    const Device& device;
    MemoryAllocator& memory_allocator;
    Scheduler& scheduler;
    Swapchain& swapchain;
    vk::SurfaceKHR& surface;
    vk::CommandPool cmdpool;
    std::vector<Frame> frames;
    boost::container::deque<Frame*> present_queue;
    boost::container::deque<Frame*> free_queue;
    std::condition_variable_any frame_cv;
    std::condition_variable free_cv;
    std::mutex swapchain_mutex;
    std::mutex queue_mutex;
    std::mutex free_mutex;
    std::jthread present_thread;
    bool blit_supported;
    bool storage_supported;
    bool use_present_thread{};
    bool presenting_frame{};
    bool wake_present_hold{};
    bool surface_needs_recreation{};
    bool presentation_unavailable{};
    std::atomic<std::size_t> image_count{};
    std::atomic<std::size_t> swapchain_image_count{};
    std::atomic<VkFormat> swapchain_image_format{};
};

}
