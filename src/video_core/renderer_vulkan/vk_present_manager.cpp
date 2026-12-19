// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <chrono>
#include <vector>

#include "common/logging.h"
#include "common/settings.h"
#include "common/thread.h"
#include "core/frontend/emu_window.h"
#include "video_core/renderer_vulkan/present/free_frame_queue.h"
#ifdef HAS_LSFG
#include "video_core/renderer_vulkan/present/lsfg_common.h"
#endif
#include "video_core/renderer_vulkan/vk_present_manager.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_swapchain.h"
#include "video_core/vulkan_common/vk_enum_string_helper.h"
#include "video_core/vulkan_common/vulkan_device.h"
#include "video_core/vulkan_common/vulkan_surface.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {


namespace {

constexpr size_t MAX_FRAMES_IN_FLIGHT = 7;
constexpr u32 MAX_PRESENT_ATTEMPTS = 3;
#ifdef HAS_LSFG
static_assert(MAX_FRAMES_IN_FLIGHT <= LSFG_MAX_TARGETS);
#endif

bool CanStoreToFrame(const vk::PhysicalDevice& physical_device, VkFormat format) {
#ifdef HAS_LSFG
    const VkFormatProperties props{physical_device.GetFormatProperties(format)};
    return (props.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) != 0;
#else
    return false;
#endif
}

bool CanBlitToSwapchain(const vk::PhysicalDevice& physical_device, VkFormat format) {
    const VkFormatProperties props{physical_device.GetFormatProperties(format)};
    return (props.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT);
}

[[nodiscard]] VkImageSubresourceLayers MakeImageSubresourceLayers() {
    return VkImageSubresourceLayers{
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
        .mipLevel = 0,
        .baseArrayLayer = 0,
        .layerCount = 1,
    };
}

[[nodiscard]] VkImageBlit MakeImageBlit(s32 frame_width, s32 frame_height, s32 swapchain_width,
                                        s32 swapchain_height) {
    return VkImageBlit{
        .srcSubresource = MakeImageSubresourceLayers(),
        .srcOffsets =
            {
                {
                    .x = 0,
                    .y = 0,
                    .z = 0,
                },
                {
                    .x = frame_width,
                    .y = frame_height,
                    .z = 1,
                },
            },
        .dstSubresource = MakeImageSubresourceLayers(),
        .dstOffsets =
            {
                {
                    .x = 0,
                    .y = 0,
                    .z = 0,
                },
                {
                    .x = swapchain_width,
                    .y = swapchain_height,
                    .z = 1,
                },
            },
    };
}

[[nodiscard]] VkImageCopy MakeImageCopy(u32 frame_width, u32 frame_height, u32 swapchain_width,
                                        u32 swapchain_height) {
    return VkImageCopy{
        .srcSubresource = MakeImageSubresourceLayers(),
        .srcOffset =
            {
                .x = 0,
                .y = 0,
                .z = 0,
            },
        .dstSubresource = MakeImageSubresourceLayers(),
        .dstOffset =
            {
                .x = 0,
                .y = 0,
                .z = 0,
            },
        .extent =
            {
                .width = (std::min)(frame_width, swapchain_width),
                .height = (std::min)(frame_height, swapchain_height),
                .depth = 1,
            },
    };
}

}

PresentManager::PresentManager(const vk::Instance& instance_,
                               Core::Frontend::EmuWindow& render_window_,
                               const Device& device_,
                               MemoryAllocator& memory_allocator_,
                               Scheduler& scheduler_,
                               Swapchain& swapchain_,
                               vk::SurfaceKHR& surface_)
    : instance{instance_}
    , render_window{render_window_}
    , device{device_}
    , memory_allocator{memory_allocator_}
    , scheduler{scheduler_}
    , swapchain{swapchain_}
    , surface{surface_}
    , blit_supported{CanBlitToSwapchain(device.GetPhysical(), swapchain.GetImageViewFormat())}
    , storage_supported{CanStoreToFrame(device.GetPhysical(), swapchain.GetImageFormat())}
{
    SetImageCount();

    auto& dld = device.GetLogical();
    cmdpool = dld.CreateCommandPool({
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .pNext = nullptr,
        .flags =
            VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = device.GetGraphicsFamily(),
    });
    auto cmdbuffers = cmdpool.Allocate(image_count);

    frames.resize(image_count);
    for (u32 i = 0; i < frames.size(); i++) {
        Frame& frame = frames[i];
        frame.index = i;
        frame.cmdbuf = vk::CommandBuffer{cmdbuffers[i], device.GetDispatchLoader()};
        frame.render_ready = dld.CreateSemaphore({
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
        });
        frame.present_done = dld.CreateFence({
            .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
            .pNext = nullptr,
            .flags = VK_FENCE_CREATE_SIGNALED_BIT,
        });
        frame.storage_capable = storage_supported;
        free_queue.push_back(&frame);
    }

    if (Settings::values.async_presentation.GetValue()) {
        EnablePresentThread();
    }
}

PresentManager::~PresentManager() = default;

void PresentManager::EnablePresentThread() {
    if (!use_present_thread) {
        present_thread = std::jthread([this](std::stop_token token) { PresentThread(token); });
        use_present_thread = true;
    }
}

Frame* PresentManager::GetRenderFrame() {
    return AcquireFreeFrame(free_queue, free_mutex, free_cv, [this](Frame* frame) {
        CheckPresentationResult(frame->present_done.Wait(), "wait for frame fence", *frame);
        CheckPresentationResult(frame->present_done.TryReset(), "reset frame fence", *frame);
    });
}

Frame* PresentManager::TryGetRenderFrame() {
    std::unique_lock lock{free_mutex};
    if (free_queue.empty()) {
        return nullptr;
    }

    for (auto it = free_queue.begin(); it != free_queue.end(); ++it) {
        Frame* frame = *it;
        const VkResult status = frame->present_done.GetStatus();
        if (status == VK_NOT_READY) {
            continue;
        }
        CheckPresentationResult(status, "query frame fence", *frame);
        free_queue.erase(it);
        CheckPresentationResult(frame->present_done.TryReset(), "reset frame fence", *frame);
        return frame;
    }
    return nullptr;
}

void PresentManager::Present(Frame* frame) {
    frame->renderer_paced = true;
    if (use_present_thread) {
        scheduler.Record([this, frame](vk::CommandBuffer) {
            std::unique_lock lock{queue_mutex};
            present_queue.push_back(frame);
            frame_cv.notify_one();
        });
    } else {
        scheduler.WaitWorker();
        CopyToSwapchain(frame);
        free_queue.push_back(frame);
    }
}

void PresentManager::PresentSubmitted(Frame* frame) {
    frame->renderer_paced = false;
    if (use_present_thread) {
        std::unique_lock lock{queue_mutex};
        present_queue.push_back(frame);
        frame_cv.notify_one();
    } else {
        CopyToSwapchain(frame);
        std::scoped_lock lock{free_mutex};
        free_queue.push_back(frame);
        free_cv.notify_one();
    }
}

void PresentManager::ReturnFrame(Frame* frame) {
    const VkSubmitInfo submit_info{
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .pNext = nullptr,
        .waitSemaphoreCount = 0U,
        .pWaitSemaphores = nullptr,
        .pWaitDstStageMask = nullptr,
        .commandBufferCount = 0U,
        .pCommandBuffers = nullptr,
        .signalSemaphoreCount = 0U,
        .pSignalSemaphores = nullptr,
    };
    {
        std::scoped_lock submit_lock{scheduler.submit_mutex};
        void(device.GetGraphicsQueue().Submit(submit_info, *frame->present_done));
    }
    std::scoped_lock lock{free_mutex};
    free_queue.push_back(frame);
    free_cv.notify_one();
}

size_t PresentManager::MaxExtraFrames() const {
    return image_count - 1;
}

bool PresentManager::NeedsStorage(const Frame* frame, bool required) const {
    return required && frame->storage_capable && !frame->storage_view;
}

void PresentManager::RecreateFrame(Frame* frame, u32 width, u32 height, VkFormat image_view_format,
                                   VkRenderPass rd, bool storage) {
    RecreateFrame(frame, width, height, swapchain.GetImageFormat(), image_view_format, rd, storage,
                  nullptr);
}

void PresentManager::RecreateFrame(Frame* frame, u32 width, u32 height,
                                   VkFormat frame_image_format, VkFormat image_view_format,
                                   VkRenderPass rd, bool storage, MemoryAllocator* allocator) {
    auto& dld = device.GetLogical();

    frame->width = width;
    frame->height = height;
    frame->format = frame_image_format;

    const bool with_storage = storage && frame->storage_capable;
    VkImageUsageFlags storage_usage = 0;
    if (with_storage) {
        storage_usage = VK_IMAGE_USAGE_STORAGE_BIT;
    }

    frame->image = (allocator != nullptr ? *allocator : memory_allocator).CreateImage({
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = nullptr,
        .flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = frame_image_format,
        .extent =
            {
                .width = width,
                .height = height,
                .depth = 1,
            },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | storage_usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0,
        .pQueueFamilyIndices = nullptr,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    });

    frame->image_view = dld.CreateImageView({
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .image = *frame->image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = image_view_format,
        .components =
            {
                .r = VK_COMPONENT_SWIZZLE_IDENTITY,
                .g = VK_COMPONENT_SWIZZLE_IDENTITY,
                .b = VK_COMPONENT_SWIZZLE_IDENTITY,
                .a = VK_COMPONENT_SWIZZLE_IDENTITY,
            },
        .subresourceRange =
            {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
    });

    frame->storage_view = vk::ImageView{};
    if (with_storage) {
        frame->storage_view = dld.CreateImageView({
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .image = *frame->image,
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = frame_image_format,
            .components =
                {
                    .r = VK_COMPONENT_SWIZZLE_IDENTITY,
                    .g = VK_COMPONENT_SWIZZLE_IDENTITY,
                    .b = VK_COMPONENT_SWIZZLE_IDENTITY,
                    .a = VK_COMPONENT_SWIZZLE_IDENTITY,
                },
            .subresourceRange =
                {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .baseMipLevel = 0,
                    .levelCount = 1,
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
        });
    }

    const VkImageView image_view{*frame->image_view};
    frame->framebuffer = dld.CreateFramebuffer({
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .renderPass = rd,
        .attachmentCount = 1,
        .pAttachments = &image_view,
        .width = width,
        .height = height,
        .layers = 1,
    });
}

void PresentManager::WaitPresent() {
    if (!use_present_thread) {
        return;
    }

    {
        std::unique_lock queue_lock{queue_mutex};
        wake_present_hold = true;
        frame_cv.notify_all();
        frame_cv.wait(queue_lock, [this] { return present_queue.empty() && !presenting_frame; });
        wake_present_hold = false;
    }

    std::scoped_lock swapchain_lock{swapchain_mutex};
}

void PresentManager::PresentThread(std::stop_token token) {
    Common::SetCurrentThreadName("VulkanPresent");
    Common::SetCurrentThreadPriority(Common::ThreadPriority::High);
    Common::SetCurrentThreadToPerformanceCores();

    using Clock = std::chrono::steady_clock;
    Clock::time_point light_start{};
    Clock::time_point light_deadline{};
    u32 light_intervals = 0;
    Clock::time_point last_real_arrival{};
    Clock::time_point last_generated_present{};
    Clock::time_point last_present_done{};
    Clock::time_point cadence_window_start = Clock::now();
    bool has_last_real_arrival = false;
    bool has_pending_generated = false;
    bool has_last_present_done = false;
    u32 pending_generation_count = 1;
    double smoothed_base_period_us = 25000.0;

    std::vector<double> present_intervals_ms;
    present_intervals_ms.reserve(256);
    u32 cadence_real_count = 0;
    u32 cadence_gen_count = 0;
    u32 light_holds = 0;

    while (!token.stop_requested()) {
        std::unique_lock lock{queue_mutex};
        frame_cv.wait(lock, token, [this] { return !present_queue.empty(); });
        if (!token.stop_requested()) {
            Frame* frame = present_queue.front();
            present_queue.pop_front();
            presenting_frame = true;
            frame_cv.notify_one();

            const auto now = Clock::now();
            if (!frame->is_generated) {
                if (has_last_real_arrival) {
                    const double dt_us = static_cast<double>(
                        std::chrono::duration_cast<std::chrono::microseconds>(now - last_real_arrival)
                            .count());
                    if (dt_us >= 4000.0 && dt_us <= 100000.0) {
                        smoothed_base_period_us = smoothed_base_period_us * 0.8 + dt_us * 0.2;
                    }
                }
                last_real_arrival = now;
                has_last_real_arrival = true;
            }

            const auto arrival = frame->light_frame_arrival;
            if (frame->renderer_paced || frame->is_generated || has_pending_generated ||
                arrival == Clock::time_point{} || wake_present_hold || frames.size() < 3) {
                light_start = {};
                light_deadline = {};
                light_intervals = 0;
            } else if (light_start == Clock::time_point{}) {
                light_start = arrival;
            } else {
                using namespace std::chrono_literals;
                if (++light_intervals == 30) {
                    const auto elapsed = arrival - light_start;
                    if (elapsed < 465ms || elapsed > 535ms) {
                        light_deadline = {};
                    } else if (light_deadline == Clock::time_point{}) {
                        light_deadline = arrival - 16'666'667ns;
                    }
                    light_start = arrival;
                    light_intervals = 0;
                }
                if (light_deadline != Clock::time_point{}) {
                    constexpr auto period = 16'666'667ns;
                    light_deadline += period;
                    if (light_deadline < arrival + 22ms) {
                        light_deadline += 400us;
                    }
                    light_deadline = std::clamp(light_deadline, arrival, arrival + 26ms);
                    if (light_deadline > now) {
                        ++light_holds;
                        frame_cv.wait_until(lock, token, light_deadline, [this] {
                            return wake_present_hold || present_queue.size() >= 2 ||
                                   (!present_queue.empty() &&
                                    present_queue.front()->light_frame_arrival ==
                                        std::chrono::steady_clock::time_point{});
                        });
                    }
                }
            }

            Clock::time_point hold_until = now;
            if (frame->is_generated) {
                if (frame->generation_index > 0 && has_pending_generated) {
                    const u32 total_steps = std::max<u32>(1u, frame->generation_count) + 1u;
                    const s64 offset_us = static_cast<s64>(
                        smoothed_base_period_us * static_cast<double>(frame->generation_index) /
                        static_cast<double>(total_steps));
                    hold_until = last_generated_present + std::chrono::microseconds(offset_us);
                }
            } else if (has_pending_generated) {
                const u32 total_steps = std::max<u32>(1u, pending_generation_count) + 1u;
                const s64 offset_us = static_cast<s64>(
                    smoothed_base_period_us * static_cast<double>(pending_generation_count) /
                    static_cast<double>(total_steps));
                hold_until = last_generated_present + std::chrono::microseconds(offset_us);
                has_pending_generated = false;
            }

            if (now < hold_until && present_queue.empty() && !wake_present_hold) {
                const auto coarse_deadline = hold_until - std::chrono::microseconds(1000);
                if (now < coarse_deadline) {
                    frame_cv.wait_until(lock, token, coarse_deadline, [this] {
                        return !present_queue.empty() || wake_present_hold;
                    });
                }
                if (!token.stop_requested() && present_queue.empty() && !wake_present_hold &&
                    Clock::now() < hold_until) {
                    lock.unlock();
                    while (Clock::now() < hold_until && !token.stop_requested()) {
                        std::this_thread::yield();
                    }
                    lock.lock();
                }
            }

            presenting_frame = false;
            frame_cv.notify_all();

            void(std::exchange(lock, std::unique_lock{swapchain_mutex}));
            CopyToSwapchain(frame);

            const auto done_now = Clock::now();
            if (frame->is_generated && frame->generation_index == 0) {
                last_generated_present = done_now;
                pending_generation_count = std::max<u32>(1u, frame->generation_count);
                has_pending_generated = true;
            }
            if (frame->is_generated) {
                ++cadence_gen_count;
            } else {
                ++cadence_real_count;
            }
            if (has_last_present_done) {
                const double dt_ms =
                    static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(
                                            done_now - last_present_done)
                                            .count()) /
                    1000.0;
                present_intervals_ms.push_back(dt_ms);
            }
            last_present_done = done_now;
            has_last_present_done = true;

            if (done_now - cadence_window_start >= std::chrono::seconds(1) &&
                !present_intervals_ms.empty()) {
                std::sort(present_intervals_ms.begin(), present_intervals_ms.end());
                const size_t n = present_intervals_ms.size();
                const double p10 = present_intervals_ms[n * 10 / 100];
                const double p50 = present_intervals_ms[n * 50 / 100];
                const double p90 = present_intervals_ms[n * 90 / 100];
                const double dt_max = present_intervals_ms.back();
                LOG_INFO(Render_Vulkan,
                         "PresentCadence: n={} real={} gen={} dt_p50={:.2f} dt_p10={:.2f} "
                         "dt_p90={:.2f} dt_max={:.2f} base_ms={:.2f} light_holds={}",
                         cadence_real_count + cadence_gen_count, cadence_real_count,
                         cadence_gen_count, p50, p10, p90, dt_max,
                         smoothed_base_period_us / 1000.0, light_holds);
                light_holds = 0;
                present_intervals_ms.clear();
                cadence_real_count = 0;
                cadence_gen_count = 0;
                cadence_window_start = done_now;
            }

            std::scoped_lock fl{free_mutex};
            free_queue.push_back(frame);
            free_cv.notify_one();
        }
    }
}

VkResult PresentManager::RecreateSwapchain(Frame* frame) {
    const VkResult result = swapchain.TryCreate(*surface, frame->width, frame->height);
    if (result == VK_SUCCESS) {
        SetImageCount();
    }
    return result;
}

void PresentManager::SetImageCount() {
#ifdef HAS_LSFG
    const size_t generations = Settings::FrameGenMaxGenerations();
    const size_t queued_composites = Settings::values.frame_gen_queue_target.GetValue() + 1;
    image_count =
        std::clamp<size_t>((generations + 1) * queued_composites, swapchain.GetImageCount(),
                           MAX_FRAMES_IN_FLIGHT);
#else
    image_count = std::min<size_t>(swapchain.GetImageCount(), MAX_FRAMES_IN_FLIGHT);
#endif
    swapchain_image_count = swapchain.GetImageCount();
    swapchain_image_format = swapchain.GetImageFormat();
}

void PresentManager::DiscardFrame(Frame* frame) {
    static constexpr VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    const VkSemaphore render_ready = *frame->render_ready;
    const VkSubmitInfo submit_info{
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .pNext = nullptr,
        .waitSemaphoreCount = 1U,
        .pWaitSemaphores = &render_ready,
        .pWaitDstStageMask = &wait_stage,
        .commandBufferCount = 0U,
        .pCommandBuffers = nullptr,
        .signalSemaphoreCount = 0U,
        .pSignalSemaphores = nullptr,
    };

    VkResult result;
    {
        std::scoped_lock submit_lock{scheduler.submit_mutex};
        result = device.GetGraphicsQueue().Submit(submit_info, *frame->present_done);
    }
    CheckPresentationResult(result, "discard frame submission", *frame);
}

void PresentManager::CheckPresentationResult(VkResult result, const char* operation,
                                             const Frame& frame) {
    if (result == VK_SUCCESS) {
        return;
    }
    LOG_CRITICAL(Render_Vulkan, "{} failed: {} (frame {}: {}x{}, renderer paced={})", operation,
                 string_VkResult(result), frame.index, frame.width, frame.height,
                 frame.renderer_paced);
    if (result == VK_ERROR_DEVICE_LOST) {
        device.ReportLoss();
    }
    vk::Check(result);
}

void PresentManager::CopyToSwapchain(Frame* frame) {
    bool recreate = surface_needs_recreation || swapchain.NeedsRecreation() ||
                    swapchain.GetWidth() != frame->width || swapchain.GetHeight() != frame->height;
    VkResult retry_result = VK_SUCCESS;

    for (u32 attempt = 0; attempt < MAX_PRESENT_ATTEMPTS; ++attempt) {
        if (recreate) {
            if (surface_needs_recreation) {
#ifdef __ANDROID__
                CheckPresentationResult(swapchain.Retire(), "retire old swapchain", *frame);
                surface.reset();
                const VkResult result =
                    TryCreateSurface(instance, render_window.GetWindowInfo(), surface);
                if (result == VK_ERROR_SURFACE_LOST_KHR ||
                    result == VK_ERROR_NATIVE_WINDOW_IN_USE_KHR ||
                    result == VK_ERROR_INITIALIZATION_FAILED) {
                    retry_result = result;
                    LOG_DEBUG(Render_Vulkan, "Surface recreation deferred: {}",
                              string_VkResult(result));
                    continue;
                }
                CheckPresentationResult(result, "create replacement surface", *frame);
#endif
            }
            const VkResult result = RecreateSwapchain(frame);
            if (result == VK_ERROR_SURFACE_LOST_KHR || result == VK_ERROR_OUT_OF_DATE_KHR ||
                result == VK_INCOMPLETE) {
                retry_result = result;
                surface_needs_recreation = result == VK_ERROR_SURFACE_LOST_KHR;
                LOG_DEBUG(Render_Vulkan, "Swapchain recreation returned {} on attempt {}/{}",
                          string_VkResult(result), attempt + 1, MAX_PRESENT_ATTEMPTS);
                continue;
            }
            CheckPresentationResult(result, "recreate swapchain", *frame);
            surface_needs_recreation = false;
        }

        const VkResult result =
            swapchain.AcquireNextImage(!use_present_thread, frame->renderer_paced);
        switch (result) {
        case VK_SUCCESS:
        case VK_SUBOPTIMAL_KHR:
            presentation_unavailable = false;
            return SubmitToSwapchain(frame);
        case VK_ERROR_SURFACE_LOST_KHR:
            surface_needs_recreation = true;
            [[fallthrough]];
        case VK_ERROR_OUT_OF_DATE_KHR:
            recreate = true;
            retry_result = result;
            LOG_DEBUG(Render_Vulkan, "Acquire returned {} on attempt {}/{} (frame {}x{})",
                      string_VkResult(result), attempt + 1, MAX_PRESENT_ATTEMPTS, frame->width,
                      frame->height);
            break;
        default:
            CheckPresentationResult(result, "acquire swapchain image", *frame);
            return;
        }
    }

    if (!presentation_unavailable) {
        LOG_WARNING(Render_Vulkan,
                    "Dropping frame {}x{} after {} swapchain attempts: {}",
                    frame->width, frame->height, MAX_PRESENT_ATTEMPTS,
                    string_VkResult(retry_result));
        presentation_unavailable = true;
    }
    DiscardFrame(frame);
}

void PresentManager::SubmitToSwapchain(Frame* frame) {
    const vk::CommandBuffer cmdbuf{frame->cmdbuf};
    const VkCommandBufferBeginInfo begin_info{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .pNext = nullptr,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        .pInheritanceInfo = nullptr,
    };
    CheckPresentationResult(cmdbuf.TryBegin(begin_info), "begin swapchain command buffer", *frame);

    const VkImage image{swapchain.CurrentImage()};
    const VkExtent2D extent = swapchain.GetExtent();
    const std::array pre_barriers{
        VkImageMemoryBarrier{
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .pNext = nullptr,
            .srcAccessMask = 0,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = image,
            .subresourceRange{
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = VK_REMAINING_ARRAY_LAYERS,
            },
        },
        VkImageMemoryBarrier{
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .pNext = nullptr,
            .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = *frame->image,
            .subresourceRange{
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = VK_REMAINING_ARRAY_LAYERS,
            },
        },
    };
    const std::array post_barriers{
        VkImageMemoryBarrier{
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .pNext = nullptr,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = image,
            .subresourceRange{
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = VK_REMAINING_ARRAY_LAYERS,
            },
        },
        VkImageMemoryBarrier{
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .pNext = nullptr,
            .srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
            .dstAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_GENERAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = *frame->image,
            .subresourceRange{
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = VK_REMAINING_ARRAY_LAYERS,
            },
        },
    };

    cmdbuf.PipelineBarrier(vk::PIPELINE_STAGE_GRAPHICS_COMPUTE_TRANSFER, VK_PIPELINE_STAGE_TRANSFER_BIT, {},
                           {}, {}, pre_barriers);

    if (blit_supported) {
        cmdbuf.BlitImage(*frame->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         MakeImageBlit(frame->width, frame->height, extent.width, extent.height),
                         VK_FILTER_LINEAR);
    } else {
        cmdbuf.CopyImage(*frame->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         MakeImageCopy(frame->width, frame->height, extent.width, extent.height));
    }

    cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, {},
                           {}, {}, post_barriers);

    CheckPresentationResult(cmdbuf.TryEnd(), "end swapchain command buffer", *frame);

    const VkSemaphore present_semaphore = swapchain.CurrentPresentSemaphore();
    const VkSemaphore render_semaphore = swapchain.CurrentRenderSemaphore();
    const std::array wait_semaphores = {present_semaphore, *frame->render_ready};

    static constexpr std::array<VkPipelineStageFlags, 2> wait_stage_masks{
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
    };

    const VkSemaphore present_timeline =
        frame->renderer_paced ? VK_NULL_HANDLE : swapchain.PresentTimeline();
    const bool signal_timeline = present_timeline != VK_NULL_HANDLE;
    const std::array signal_semaphores{render_semaphore, present_timeline};
    const std::array<u64, 2> signal_values{0, swapchain.NextPresentTimelineValue()};
    const VkTimelineSemaphoreSubmitInfo timeline_info{
        .sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
        .pNext = nullptr,
        .waitSemaphoreValueCount = 0,
        .pWaitSemaphoreValues = nullptr,
        .signalSemaphoreValueCount = 2,
        .pSignalSemaphoreValues = signal_values.data(),
    };

    const VkSubmitInfo submit_info{
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .pNext = signal_timeline ? &timeline_info : nullptr,
        .waitSemaphoreCount = 2U,
        .pWaitSemaphores = wait_semaphores.data(),
        .pWaitDstStageMask = wait_stage_masks.data(),
        .commandBufferCount = 1,
        .pCommandBuffers = cmdbuf.address(),
        .signalSemaphoreCount = signal_timeline ? 2U : 1U,
        .pSignalSemaphores = signal_semaphores.data(),
    };

    VkResult submit_result;
    {
        std::scoped_lock submit_lock{scheduler.submit_mutex};
        submit_result = device.GetGraphicsQueue().Submit(submit_info, *frame->present_done);
    }
    CheckPresentationResult(submit_result, "submit swapchain copy", *frame);

    if (signal_timeline) {
        swapchain.MarkPresentTimelineSubmitted();
    }

    switch (const VkResult result = swapchain.Present(render_semaphore)) {
    case VK_SUCCESS:
    case VK_SUBOPTIMAL_KHR:
    case VK_ERROR_OUT_OF_DATE_KHR:
        break;
    case VK_ERROR_SURFACE_LOST_KHR:
        LOG_DEBUG(Render_Vulkan, "Surface lost after swapchain copy (frame {}x{})", frame->width,
                  frame->height);
        surface_needs_recreation = true;
        break;
    default:
        CheckPresentationResult(result, "present swapchain image", *frame);
        break;
    }
}

}
