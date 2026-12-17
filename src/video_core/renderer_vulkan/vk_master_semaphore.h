// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2020 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <queue>

#include "common/common_types.h"
#include "common/polyfill_thread.h"
#include "video_core/renderer_vulkan/vk_nx2_sync.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {

class Device;

class MasterSemaphore {
    using Waitable = std::pair<u64, vk::Fence>;

public:
    explicit MasterSemaphore(const Device& device);
    ~MasterSemaphore();

    [[nodiscard]] u64 CurrentTick() const noexcept {
        return current_tick.load(std::memory_order_acquire);
    }

    [[nodiscard]] u64 KnownGpuTick() const noexcept {
        return gpu_tick.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool IsFree(u64 tick) const noexcept {
        return KnownGpuTick() >= tick;
    }

    [[nodiscard]] u64 NextTick() noexcept {
        return current_tick.fetch_add(1, std::memory_order_release);
    }

    void Refresh() { vk::Check(TryRefresh()); }
    [[nodiscard]] VkResult TryRefresh();

    void Wait(u64 tick) { vk::Check(TryWait(tick)); }
    [[nodiscard]] VkResult TryWait(u64 tick);

    Nx2Sync::ImportWarmup& HostImportWarmup() {
        return import_warmup;
    }

    VkResult SubmitQueue(vk::CommandBuffer& cmdbuf, vk::CommandBuffer& upload_cmdbuf,
                         VkSemaphore signal_semaphore, VkSemaphore wait_semaphore, u64 host_tick);

private:
    VkResult SubmitQueueTimeline(vk::CommandBuffer& cmdbuf, vk::CommandBuffer& upload_cmdbuf,
                                 VkSemaphore signal_semaphore, VkSemaphore wait_semaphore,
                                 u64 host_tick);
    VkResult SubmitQueueFence(vk::CommandBuffer& cmdbuf, vk::CommandBuffer& upload_cmdbuf,
                              VkSemaphore signal_semaphore, VkSemaphore wait_semaphore,
                              u64 host_tick);

    void WaitThread(std::stop_token token);

    [[nodiscard]] VkResult GetFreeFence(vk::Fence& fence);

private:
    Nx2Sync::ImportWarmup import_warmup;
    Nx2Sync::TimelineWaits timeline_waits;
    const Device& device;
    vk::Semaphore semaphore;
    std::atomic<u64> gpu_tick{0};
    std::atomic<u64> current_tick{1};
    std::mutex wait_mutex;
    std::mutex free_mutex;
    std::condition_variable_any wait_cv;
    std::condition_variable fence_cv;
    VkResult fence_failure{VK_SUCCESS};
    std::queue<Waitable> wait_queue;
    std::deque<vk::Fence> free_queue;
    std::jthread debug_thread;
    std::jthread wait_thread;
};

}
