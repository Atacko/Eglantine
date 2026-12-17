// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2019 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <limits>

#ifdef __ANDROID__
#include <android/api-level.h>
#endif

#include "common/logging.h"
#include "common/settings.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_swapchain.h"
#include "video_core/vulkan_common/vk_enum_string_helper.h"
#include "video_core/vulkan_common/vulkan_device.h"

namespace Vulkan {

VkResult Swapchain::AcquireNextImage(bool may_flush, bool renderer_paced) {
    if (is_outdated || !swapchain || images.empty()) {
        is_outdated = true;
        return VK_ERROR_OUT_OF_DATE_KHR;
    }

    if (const u64 tick = present_semaphore_ticks.Pending(frame_index); tick != 0) {
        u64 completed_tick{};
        if (const VkResult result = present_timeline.TryGetCounter(completed_tick);
            result != VK_SUCCESS) {
            LOG_ERROR(Render_Vulkan, "Read present timeline for slot {} failed: {}", frame_index,
                      string_VkResult(result));
            return result;
        }
        if (completed_tick < tick) {
            VkResult result;
            do {
                result = present_timeline.WaitResult(tick);
            } while (result == VK_TIMEOUT);
            if (result != VK_SUCCESS) {
                LOG_ERROR(Render_Vulkan, "Wait for present timeline tick {} in slot {} failed: {}",
                          tick, frame_index, string_VkResult(result));
                return result;
            }
        }
    }
    u32 acquired_index{};
    const VkResult result = device.GetLogical().AcquireNextImageKHR(
        *swapchain, (std::numeric_limits<u64>::max)(), *present_semaphores[frame_index],
        VK_NULL_HANDLE, &acquired_index);
    switch (result) {
    case VK_SUCCESS:
        break;
    case VK_SUBOPTIMAL_KHR:
        is_suboptimal = true;
        break;
    case VK_ERROR_OUT_OF_DATE_KHR:
        is_outdated = true;
        return result;
    default:
        return result;
    }

    if (acquired_index >= resource_ticks.size()) {
        LOG_ERROR(Render_Vulkan, "Acquire returned image index {} for {} swapchain images",
                  acquired_index, resource_ticks.size());
        return VK_ERROR_UNKNOWN;
    }
    if (WaitsForRendererTick(renderer_paced, static_cast<bool>(present_timeline))) {
        const VkResult wait_result = WaitForRendererTick(resource_ticks[acquired_index], may_flush);
        if (wait_result != VK_SUCCESS) {
            return wait_result;
        }
        resource_ticks[acquired_index] = scheduler.CurrentTick();
    }
    image_index = acquired_index;
    return result;
}

VkResult Swapchain::WaitForRendererTick(u64 tick, bool may_flush) {
#ifdef __ANDROID__
    if (android_get_device_api_level() >= 30) {
        return scheduler.TryWait(tick, 0.0, may_flush);
    }
#endif
    double target_fps = 0.0;
    switch (Settings::values.frame_pacing_mode.GetValue()) {
    case Settings::FramePacingMode::Target_Auto:
        break;
    case Settings::FramePacingMode::Target_30:
        target_fps = 30.0;
        break;
    case Settings::FramePacingMode::Target_60:
        target_fps = 60.0;
        break;
    case Settings::FramePacingMode::Target_90:
        target_fps = 90.0;
        break;
    case Settings::FramePacingMode::Target_120:
        target_fps = 120.0;
        break;
    }
    return scheduler.TryWait(tick, target_fps, may_flush);
}

VkResult Swapchain::Present(VkSemaphore render_semaphore) {
    const auto present_queue{device.GetPresentQueue()};
    const VkPresentInfoKHR present_info{
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .pNext = nullptr,
        .waitSemaphoreCount = render_semaphore ? 1U : 0U,
        .pWaitSemaphores = &render_semaphore,
        .swapchainCount = 1,
        .pSwapchains = swapchain.address(),
        .pImageIndices = &image_index,
        .pResults = nullptr,
    };
    std::scoped_lock lock{scheduler.submit_mutex};
    const VkResult result = present_queue.Present(present_info);
    switch (result) {
    case VK_SUCCESS:
        break;
    case VK_SUBOPTIMAL_KHR:
        LOG_DEBUG(Render_Vulkan, "Suboptimal swapchain");
        break;
    case VK_ERROR_OUT_OF_DATE_KHR:
        is_outdated = true;
        break;
    default:
        return result;
    }
    ++frame_index;
    if (frame_index >= image_count) {
        frame_index = 0;
    }
    return result;
}

}
