// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2019 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/logging.h"
#include "common/settings.h"
#include "core/frontend/framebuffer_layout.h"
#include "video_core/renderer_vulkan/vk_swapchain.h"
#include "video_core/vulkan_common/vk_enum_string_helper.h"
#include "video_core/vulkan_common/vulkan_device.h"

namespace Vulkan {

Swapchain::Swapchain(
    VkSurfaceKHR_T* surface_,
    const Device& device_,
    Scheduler& scheduler_,
    const Layout::FramebufferLayout& layout)
    : surface(surface_)
    , device{device_}
    , scheduler{scheduler_}
{
    // VTX-HLE presents frames the renderer's scheduler did not render (PresentTimeline).
    if (Settings::ResolveNvnHle().hle && device.HasTimelineSemaphore()) {
        static constexpr VkSemaphoreTypeCreateInfo timeline_ci{
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
            .pNext = nullptr,
            .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
            .initialValue = 0,
        };
        present_timeline = device.GetLogical().CreateSemaphore({
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
            .pNext = &timeline_ci,
            .flags = 0,
        });
    }
    const VkResult result = TryCreate(surface, layout.width, layout.height);
    if (result != VK_SUCCESS) {
        LOG_ERROR(Render_Vulkan, "Initial swapchain creation failed at {}x{}: {}", layout.width,
                  layout.height, string_VkResult(result));
        vk::Check(result);
    }
}

} // namespace Vulkan
