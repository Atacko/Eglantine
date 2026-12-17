// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2020 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <utility>

#include "common/logging.h"
#include "video_core/renderer_vulkan/vk_master_semaphore.h"
#include "video_core/vulkan_common/vk_enum_string_helper.h"
#include "video_core/vulkan_common/vulkan_device.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {

MasterSemaphore::~MasterSemaphore() = default;

VkResult MasterSemaphore::TryRefresh() {
    if (!semaphore) {
        return VK_SUCCESS;
    }

    u64 this_tick{};
    u64 counter{};
    do {
        this_tick = gpu_tick.load(std::memory_order_acquire);
        const VkResult result = semaphore.TryGetCounter(counter);
        if (result != VK_SUCCESS) {
            LOG_CRITICAL(Render_Vulkan, "Reading GPU timeline at completed tick {} failed: {}",
                         this_tick, string_VkResult(result));
            return result;
        }
        if (counter < this_tick) {
            return VK_SUCCESS;
        }
    } while (!gpu_tick.compare_exchange_weak(this_tick, counter, std::memory_order_release,
                                             std::memory_order_relaxed));
    return VK_SUCCESS;
}

VkResult MasterSemaphore::TryWait(u64 tick) {
    if (IsFree(tick)) {
        return VK_SUCCESS;
    }
    if (!semaphore) {
        std::unique_lock lock{wait_mutex};
        fence_cv.wait(lock, [this, tick] { return IsFree(tick) || fence_failure != VK_SUCCESS; });
        return IsFree(tick) ? VK_SUCCESS : fence_failure;
    }

    const auto wait_for_tick = [this](u64 value) {
        VkResult result;
        do {
            result = semaphore.WaitResult(value);
        } while (result == VK_TIMEOUT);
        if (result != VK_SUCCESS) {
            LOG_CRITICAL(Render_Vulkan, "Waiting for GPU tick {} failed: {}", value,
                         string_VkResult(result));
            return result;
        }
        u64 completed = KnownGpuTick();
        while (completed < value &&
               !gpu_tick.compare_exchange_weak(completed, value, std::memory_order_release,
                                               std::memory_order_relaxed)) {
        }
        return VK_SUCCESS;
    };
    if (Nx2Sync::MergeWaits()) {
        return timeline_waits.Run(tick, [this](u64 value) { return IsFree(value); },
                                  [this] { return TryRefresh(); }, wait_for_tick);
    }
    const VkResult result = TryRefresh();
    if (result != VK_SUCCESS || IsFree(tick)) {
        return result;
    }
    const VkResult wait_result = wait_for_tick(tick);
    return wait_result == VK_SUCCESS ? TryRefresh() : wait_result;
}

VkResult MasterSemaphore::SubmitQueue(vk::CommandBuffer& cmdbuf, vk::CommandBuffer& upload_cmdbuf,
                                      VkSemaphore signal_semaphore, VkSemaphore wait_semaphore,
                                      u64 host_tick) {
    if (Nx2Sync::HostImportChunks()) {
        import_warmup.Close();
    }
    if (semaphore) {
        return SubmitQueueTimeline(cmdbuf, upload_cmdbuf, signal_semaphore, wait_semaphore,
                                   host_tick);
    } else {
        return SubmitQueueFence(cmdbuf, upload_cmdbuf, signal_semaphore, wait_semaphore, host_tick);
    }
}

static constexpr VkPipelineStageFlags wait_stage_mask = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                                        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;

namespace {
constexpr std::pair<std::array<VkCommandBufferSubmitInfo, 2>, u32> MakeCommandBufferSubmitInfos(
    VkCommandBuffer cmdbuf, VkCommandBuffer upload_cmdbuf) noexcept {
    std::array<VkCommandBufferSubmitInfo, 2> infos{};
    u32 count = 0;
    if (upload_cmdbuf != VK_NULL_HANDLE) {
        infos[count++] = VkCommandBufferSubmitInfo{
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
            .pNext = nullptr,
            .commandBuffer = upload_cmdbuf,
            .deviceMask = 0,
        };
    }
    infos[count++] = VkCommandBufferSubmitInfo{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
        .pNext = nullptr,
        .commandBuffer = cmdbuf,
        .deviceMask = 0,
    };
    return {infos, count};
}

constexpr std::pair<std::array<VkCommandBuffer, 2>, u32> MakeCommandBuffers(
    VkCommandBuffer cmdbuf, VkCommandBuffer upload_cmdbuf) noexcept {
    std::array<VkCommandBuffer, 2> cmdbuffers{};
    u32 count = 0;
    if (upload_cmdbuf != VK_NULL_HANDLE) {
        cmdbuffers[count++] = upload_cmdbuf;
    }
    cmdbuffers[count++] = cmdbuf;
    return {cmdbuffers, count};
}
}

VkResult MasterSemaphore::SubmitQueueTimeline(vk::CommandBuffer& cmdbuf,
                                              vk::CommandBuffer& upload_cmdbuf,
                                              VkSemaphore signal_semaphore,
                                              VkSemaphore wait_semaphore, u64 host_tick) {
    const VkSemaphore timeline_semaphore = *semaphore;

    if (device.HasSynchronization2()) {
        const auto [cmdbuffer_infos, num_cmdbuffers] =
            MakeCommandBufferSubmitInfos(*cmdbuf, *upload_cmdbuf);

        std::array<VkSemaphoreSubmitInfo, 2> signal_infos{{
            {
                .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                .pNext = nullptr,
                .semaphore = timeline_semaphore,
                .value = host_tick,
                .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                .deviceIndex = 0,
            },
            {},
        }};
        u32 num_signal_semaphores = 1;
        if (signal_semaphore) {
            signal_infos[1] = VkSemaphoreSubmitInfo{
                .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                .pNext = nullptr,
                .semaphore = signal_semaphore,
                .value = 0,
                .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                .deviceIndex = 0,
            };
            num_signal_semaphores = 2;
        }

        const u32 num_wait_semaphores = wait_semaphore ? 1 : 0;
        const VkSemaphoreSubmitInfo wait_info{
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
            .pNext = nullptr,
            .semaphore = wait_semaphore,
            .value = 0,
            .stageMask = static_cast<VkPipelineStageFlags2>(wait_stage_mask),
            .deviceIndex = 0,
        };

        const VkSubmitInfo2 submit_info2{
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
            .pNext = nullptr,
            .flags = 0,
            .waitSemaphoreInfoCount = num_wait_semaphores,
            .pWaitSemaphoreInfos = num_wait_semaphores ? &wait_info : nullptr,
            .commandBufferInfoCount = num_cmdbuffers,
            .pCommandBufferInfos = cmdbuffer_infos.data(),
            .signalSemaphoreInfoCount = num_signal_semaphores,
            .pSignalSemaphoreInfos = signal_infos.data(),
        };
        return device.GetGraphicsQueue().Submit2(submit_info2);
    }

    const u32 num_signal_semaphores = signal_semaphore ? 2 : 1;
    const std::array signal_values{host_tick, u64(0)};
    const std::array signal_semaphores{timeline_semaphore, signal_semaphore};

    const auto [cmdbuffers, num_cmdbuffers] = MakeCommandBuffers(*cmdbuf, *upload_cmdbuf);

    const u32 num_wait_semaphores = wait_semaphore ? 1 : 0;
    const VkSemaphore* p_wait_sems =
        (num_wait_semaphores > 0) ? &wait_semaphore : nullptr;
    const VkPipelineStageFlags* p_wait_masks =
        (num_wait_semaphores > 0) ? &wait_stage_mask : nullptr;
    const VkSemaphore* p_signal_sems =
        (num_signal_semaphores > 0) ? signal_semaphores.data() : nullptr;
    const u64 wait_zero = 0;
    const VkTimelineSemaphoreSubmitInfo timeline_si{
        .sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
        .pNext = nullptr,
        .waitSemaphoreValueCount = num_wait_semaphores,
        .pWaitSemaphoreValues    = num_wait_semaphores ? &wait_zero : nullptr,
        .signalSemaphoreValueCount = num_signal_semaphores,
        .pSignalSemaphoreValues = signal_values.data(),
    };
    const VkSubmitInfo submit_info{
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .pNext = &timeline_si,
        .waitSemaphoreCount = num_wait_semaphores,
        .pWaitSemaphores = p_wait_sems,
        .pWaitDstStageMask = p_wait_masks,
        .commandBufferCount = num_cmdbuffers,
        .pCommandBuffers = cmdbuffers.data(),
        .signalSemaphoreCount = num_signal_semaphores,
        .pSignalSemaphores = p_signal_sems,
    };

    return device.GetGraphicsQueue().Submit(submit_info);
}

VkResult MasterSemaphore::SubmitQueueFence(vk::CommandBuffer& cmdbuf,
                                           vk::CommandBuffer& upload_cmdbuf,
                                           VkSemaphore signal_semaphore, VkSemaphore wait_semaphore,
                                           u64 host_tick) {
    if (device.HasSynchronization2()) {
        const auto [cmdbuffer_infos, num_cmdbuffers] =
            MakeCommandBufferSubmitInfos(*cmdbuf, *upload_cmdbuf);

        const u32 num_signal_semaphores = signal_semaphore ? 1 : 0;
        const VkSemaphoreSubmitInfo signal_info{
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
            .pNext = nullptr,
            .semaphore = signal_semaphore,
            .value = 0,
            .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            .deviceIndex = 0,
        };

        const u32 num_wait_semaphores = wait_semaphore ? 1 : 0;
        const VkSemaphoreSubmitInfo wait_info{
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
            .pNext = nullptr,
            .semaphore = wait_semaphore,
            .value = 0,
            .stageMask = static_cast<VkPipelineStageFlags2>(wait_stage_mask),
            .deviceIndex = 0,
        };

        const VkSubmitInfo2 submit_info2{
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
            .pNext = nullptr,
            .flags = 0,
            .waitSemaphoreInfoCount = num_wait_semaphores,
            .pWaitSemaphoreInfos = num_wait_semaphores ? &wait_info : nullptr,
            .commandBufferInfoCount = num_cmdbuffers,
            .pCommandBufferInfos = cmdbuffer_infos.data(),
            .signalSemaphoreInfoCount = num_signal_semaphores,
            .pSignalSemaphoreInfos = num_signal_semaphores ? &signal_info : nullptr,
        };

        vk::Fence fence;
        if (const VkResult result = GetFreeFence(fence); result != VK_SUCCESS) {
            return result;
        }
        auto result = device.GetGraphicsQueue().Submit2(submit_info2, *fence);

        if (result == VK_SUCCESS) {
            std::scoped_lock lock{wait_mutex};
            wait_queue.emplace(host_tick, std::move(fence));
            wait_cv.notify_one();
        }

        return result;
    }

    const u32 num_signal_semaphores = signal_semaphore ? 1 : 0;
    const u32 num_wait_semaphores = wait_semaphore ? 1 : 0;

    const VkSemaphore* p_wait_sems =
            (num_wait_semaphores > 0) ? &wait_semaphore : nullptr;
    const VkPipelineStageFlags* p_wait_masks =
        (num_wait_semaphores > 0) ? &wait_stage_mask : nullptr;
    const VkSemaphore* p_signal_sems =
        (num_signal_semaphores > 0) ? &signal_semaphore : nullptr;
    const auto [cmdbuffers, num_cmdbuffers] = MakeCommandBuffers(*cmdbuf, *upload_cmdbuf);

    const VkSubmitInfo submit_info{
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .pNext = nullptr,
        .waitSemaphoreCount = num_wait_semaphores,
        .pWaitSemaphores = p_wait_sems,
        .pWaitDstStageMask = p_wait_masks,
        .commandBufferCount = num_cmdbuffers,
        .pCommandBuffers = cmdbuffers.data(),
        .signalSemaphoreCount = num_signal_semaphores,
        .pSignalSemaphores = p_signal_sems,
    };

    vk::Fence fence;
    if (const VkResult result = GetFreeFence(fence); result != VK_SUCCESS) {
        return result;
    }
    auto result = device.GetGraphicsQueue().Submit(submit_info, *fence);

    if (result == VK_SUCCESS) {
        std::scoped_lock lock{wait_mutex};
        wait_queue.emplace(host_tick, std::move(fence));
        wait_cv.notify_one();
    }

    return result;
}

void MasterSemaphore::WaitThread(std::stop_token token) {
    while (!token.stop_requested()) {
        u64 host_tick;
        vk::Fence fence;
        {
            std::unique_lock lock{wait_mutex};
            wait_cv.wait(lock, token, [this] { return !wait_queue.empty(); });
            if (token.stop_requested()) {
                return;
            }
            std::tie(host_tick, fence) = std::move(wait_queue.front());
            wait_queue.pop();
        }

        VkResult result = fence.Wait();
        const char* operation = "Waiting on";
        if (result == VK_SUCCESS) {
            result = fence.TryReset();
            operation = "Resetting";
        }
        if (result != VK_SUCCESS) {
            LOG_CRITICAL(Render_Vulkan, "{} fence for GPU tick {} failed: {}", operation,
                         host_tick, string_VkResult(result));
            {
                std::scoped_lock lock{wait_mutex};
                wait_queue.emplace(host_tick, std::move(fence));
                fence_failure = result;
            }
            fence_cv.notify_all();
            return;
        }

        {
            std::scoped_lock lock{free_mutex};
            free_queue.push_front(std::move(fence));
        }
        {
            std::scoped_lock lock{wait_mutex};
            gpu_tick.store(host_tick, std::memory_order_release);
        }
        fence_cv.notify_all();
    }
}

VkResult MasterSemaphore::GetFreeFence(vk::Fence& fence) {
    {
        std::scoped_lock lock{wait_mutex};
        if (fence_failure != VK_SUCCESS) {
            return fence_failure;
        }
    }
    {
        std::scoped_lock lock{free_mutex};
        if (!free_queue.empty()) {
            fence = std::move(free_queue.back());
            free_queue.pop_back();
            return VK_SUCCESS;
        }
    }
    static constexpr VkFenceCreateInfo fence_ci{
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .pNext = nullptr, .flags = 0};
    const VkResult result = device.GetLogical().CreateFence(fence_ci, fence);
    if (result != VK_SUCCESS) {
        LOG_ERROR(Render_Vulkan, "Allocating a GPU submission fence failed: {}",
                  string_VkResult(result));
    }
    return result;
}

}
