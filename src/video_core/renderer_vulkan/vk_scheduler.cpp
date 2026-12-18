// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2019 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <chrono>
#include <algorithm>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#include <fmt/format.h>

#include "video_core/renderer_vulkan/vk_query_cache.h"

#include "common/logging.h"
#include "common/settings.h"
#include "common/thread.h"
#include "video_core/gpu_logging/gpu_logging.h"
#include "video_core/nx2_perf.h"
#include "video_core/nx2_profile.h"
#include "video_core/renderer_vulkan/end_renderpass_barriers.h"
#include "video_core/renderer_vulkan/upload_batch.h"
#include "video_core/renderer_vulkan/vk_command_pool.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_master_semaphore.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_gpu_pass_timer.h"
#include "video_core/renderer_vulkan/vk_state_tracker.h"
#include "video_core/renderer_vulkan/vk_texture_cache.h"
#include "video_core/vulkan_common/vk_enum_string_helper.h"
#include "video_core/vulkan_common/vulkan_device.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {

void Scheduler::CommandChunk::ExecuteAll(vk::CommandBuffer cmdbuf, Scheduler& scheduler) {
    auto command = first;
    while (command != nullptr) {
        auto next = command->GetNext();
        command->Execute(cmdbuf, scheduler);
        command->~Command();
        command = next;
    }
    submit = false;
    command_offset = 0;
    first = nullptr;
    last = nullptr;
}

Scheduler::Scheduler(const Device& device_, StateTracker& state_tracker_)
    : device{device_}, state_tracker{state_tracker_},
      master_semaphore{std::make_unique<MasterSemaphore>(device)},
      command_pool{std::make_unique<CommandPool>(*master_semaphore, device)},
      upload_batch{std::make_unique<UploadBatch>()} {
    if (GpuPassTimer::Enabled()) {
        pass_timer = std::make_unique<GpuPassTimer>(device);
    }
    AcquireNewChunk();
    AllocateWorkerCommandBuffer();
    worker_thread = std::jthread([this](std::stop_token token) { WorkerThread(token); });
}

Scheduler::~Scheduler() = default;

void Scheduler::MarkGpuTime(GpuTime category) {
    if (!pass_timer) {
        return;
    }
    Record([this, category](vk::CommandBuffer cmdbuf) { pass_timer->Category(cmdbuf, category); });
}

Scheduler::GpuTimeScope::~GpuTimeScope() {
    if (scheduler != nullptr) {
        scheduler->MarkGpuTime(GpuTime::Outside);
    }
}

u64 Scheduler::Flush(VkSemaphore signal_semaphore, VkSemaphore wait_semaphore) {
    if (VideoCommon::GpuSplit::check_owner) [[unlikely]] {
        VideoCommon::GpuSplit::CheckOwner("Scheduler::Flush");
    }
    VideoCommon::Nx2Profile::AddFlush();
    const u64 signal_value = SubmitExecution(signal_semaphore, wait_semaphore);
    AllocateNewContext();
    last_flush = std::chrono::steady_clock::now();
    return signal_value;
}

bool Scheduler::DeferFlush() {
    static const s64 interval_us = [] {
        const char* value = std::getenv("EDEN_NX2_FENCE_FLUSH_US");
        if (value != nullptr) {
            return static_cast<s64>(std::atoll(value));
        }
        return VideoCommon::Nx2Perf::On(VideoCommon::Nx2Perf::Opt::FenceFlush) ? s64{5000} : s64{500};
    }();
    if (interval_us <= 0 || !VideoCommon::GpuSplit::OnBackThread() ||
        std::chrono::steady_clock::now() - last_flush >= std::chrono::microseconds{interval_us}) {
        return false;
    }
    deferred_flush_tick.store(CurrentTick(), std::memory_order_release);
    return true;
}

bool Scheduler::DeferListCopyFlush() {
    if (!Nx2Sync::MergeWaits()) {
        return !VideoCommon::Nx2Perf::On(VideoCommon::Nx2Perf::Opt::FenceFlush) && DeferFlush();
    }
    if (!VideoCommon::GpuSplit::OnBackThread() ||
        VideoCommon::GpuSplit::Get().FrontWaitsForBack() ||
        std::chrono::steady_clock::now() - last_flush >= std::chrono::microseconds{100}) {
        return false;
    }
    deferred_flush_tick.store(CurrentTick(), std::memory_order_release);
    return true;
}

void Scheduler::FlushDeferred() {
    const u64 tick = deferred_flush_tick.load(std::memory_order_acquire);
    if (tick == 0) {
        return;
    }
    auto& split = VideoCommon::GpuSplit::Get();
    if (!VideoCommon::GpuSplit::OnBackThread() && split.BackRunning()) {
        if (WaitSubmitted(tick) || split.BackRunning()) {
            return;
        }
    }
    Flush();
}

bool Scheduler::WaitSubmitted(u64 tick) {
    if (IsSubmitted(tick)) {
        return true;
    }
    auto& split = VideoCommon::GpuSplit::Get();
    split.RequestIdleHook();
    const auto start = std::chrono::steady_clock::now();
    for (;;) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{2};
        submitted_ticks.Wait(
            tick + 1, std::chrono::microseconds{5}, deadline,
            [&] { return IsSubmitted(tick) || !split.BackRunning(); }, std::chrono::milliseconds{1});
        if (IsSubmitted(tick)) {
            return true;
        }
        if (!split.BackRunning()) {
            return IsSubmitted(tick);
        }
        LOG_WARNING(Render_Vulkan, "Waited {} s for the GPU thread to submit tick {}",
                    std::chrono::duration_cast<std::chrono::seconds>(
                        std::chrono::steady_clock::now() - start)
                        .count(),
                    tick);
        split.RequestIdleHook();
    }
}

VkResult Scheduler::FlushForWait(u64 tick) try {
    Flush();
    return VK_SUCCESS;
} catch (const vk::Exception& exception) {
    LOG_CRITICAL(Render_Vulkan, "Flushing commands to wait for GPU tick {} failed: {}", tick,
                 exception.what());
    return exception.GetResult();
}

void Scheduler::Finish(VkSemaphore signal_semaphore, VkSemaphore wait_semaphore) {
    if (VideoCommon::GpuSplit::check_owner) [[unlikely]] {
        VideoCommon::GpuSplit::CheckOwner("Scheduler::Finish");
    }
    if (Nx2Sync::MergeWaits()) {
        if (uploads_pending) {
            FlushUploads();
        }
        EndPendingOperations();
        if (!commands_pending && !signal_semaphore && !wait_semaphore) {
            master_semaphore->Wait(CurrentTick() - 1);
            return;
        }
    }
    const u64 presubmit_tick = CurrentTick();
    SubmitExecution(signal_semaphore, wait_semaphore);
    Wait(presubmit_tick);
    AllocateNewContext();
}

void Scheduler::WaitWorker() {
    DispatchWork();

    {
        std::unique_lock ql{queue_mutex};
        event_cv.wait(ql, [this] { return work_queue.empty(); });
    }

    std::scoped_lock el{execution_mutex};
}

void Scheduler::DispatchWork() {
    if (VideoCommon::GpuSplit::check_owner) [[unlikely]] {
        VideoCommon::GpuSplit::CheckOwner("Scheduler::DispatchWork");
    }
    if (uploads_pending) {
        FlushUploads();
    }
    if (pass_held) {
        ReleasePass();
    }
    if (chunk && !chunk->Empty()) {
        bool wake;
        {
            std::scoped_lock ql{queue_mutex};
            work_queue.push(std::move(chunk));
            wake = worker_waiting;
        }
        if (wake) {
            event_cv.notify_all();
        }
        AcquireNewChunk();
    }
}

void Scheduler::RecordUpload(VkBuffer src, VkBuffer dst, std::span<const VkBufferCopy> copies) {
    if (VideoCommon::GpuSplit::check_owner) {
        VideoCommon::GpuSplit::CheckOwner("Scheduler::RecordUpload");
    }
    for (const VkBufferCopy& copy : copies) {
        const std::span<const VkBufferCopy> region{&copy, 1};
        if (uploads_pending && !upload_batch->CanAdd(src, dst, region)) {
            FlushUploads();
        }
        upload_batch->Add(src, dst, region);
        uploads_pending = true;
    }
}

void Scheduler::FlushUploads() {
    auto command = [copies = upload_batch->copies, groups = upload_batch->groups](
                       vk::CommandBuffer cmdbuf) { UploadBatch::Record(cmdbuf, copies, groups); };
    upload_batch->copies.clear();
    upload_batch->groups.clear();
    uploads_pending = false;
    Record(std::move(command));
}

void Scheduler::BeginRenderPassImpl(const Framebuffer* framebuffer, VkRenderPass renderpass,
                                    const VkClearValue* clear_values, u32 clear_value_count) {
    const VkFramebuffer framebuffer_handle = framebuffer->Handle();
    const VkExtent2D render_area = framebuffer->RenderArea();
    ++render_pass_serial;
    state.renderpass = framebuffer->RenderPass();
    state.framebuffer = framebuffer_handle;
    state.render_area = render_area;

    if (GPU::Logging::IsActive() && Settings::values.gpu_log_vulkan_calls.GetValue()) {
        const std::string render_pass_info =
            fmt::format("renderArea={}x{}, numImages={}", render_area.width, render_area.height,
                        framebuffer->NumImages());
        GPU::Logging::GPULogger::GetInstance().LogRenderPassBegin(render_pass_info);
    }

    std::array<VkClearValue, 9> values{};
    for (u32 i = 0; i < clear_value_count && i < values.size(); ++i) {
        values[i] = clear_values[i];
    }
    const bool after_compute = std::exchange(compute_writes_pending, false);
    render_pass_depth_written = clear_value_count != 0;
    HoldPass();
    Record([this, renderpass, framebuffer_handle, render_area, values, clear_value_count,
            after_compute, images = framebuffer->NumImages()](vk::CommandBuffer cmdbuf) {
        if (pass_timer) [[unlikely]] {
            pass_timer->PassBegin(cmdbuf, render_area.width, render_area.height, images);
        }
        const VkRenderPassBeginInfo renderpass_bi{
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
            .pNext = nullptr,
            .renderPass = renderpass,
            .framebuffer = framebuffer_handle,
            .renderArea =
                {
                    .offset = {.x = 0, .y = 0},
                    .extent = render_area,
                },
            .clearValueCount = clear_value_count,
            .pClearValues = clear_value_count != 0 ? values.data() : nullptr,
        };
        if (after_compute) {
            static constexpr VkMemoryBarrier COMPUTE_TO_GRAPHICS{
                .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                .pNext = nullptr,
                .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
                .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
            };
            cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                   VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, 0, COMPUTE_TO_GRAPHICS);
        }
        cmdbuf.BeginRenderPass(renderpass_bi, VK_SUBPASS_CONTENTS_INLINE);
    });
    num_renderpass_images = framebuffer->NumImages();
    renderpass_images = framebuffer->Images();
    renderpass_image_ranges = framebuffer->ImageRanges();
    framebuffer->MarkResolveShadowsUpToDate();
}

void Scheduler::RealizeDeferredClear() {
    if (deferred_clear.framebuffer == nullptr) {
        return;
    }
    const DeferredClear dc = deferred_clear;
    deferred_clear = {};

    std::array<VkClearValue, 9> clear_values{};
    u32 count = 0;
    const RenderPassKey& base = dc.framebuffer->RenderPassKeyBase();
    for (u32 slot = 0; slot < 8; ++slot) {
        if (base.color_formats[slot] == VideoCore::Surface::PixelFormat::Invalid) {
            continue;
        }
        clear_values[count++] = dc.color_values[slot];
    }
    if (base.depth_format != VideoCore::Surface::PixelFormat::Invalid) {
        clear_values[count++] = dc.depth_stencil_value;
    }
    const u32 color_discard_mask =
        dc.framebuffer->DiscardsMsaaColor() ? dc.color_clear_mask : 0u;
    const bool depth_stencil_discard =
        dc.depth_stencil && dc.framebuffer->DiscardsMsaaDepthStencil();
    const VkRenderPass renderpass = dc.framebuffer->RenderPassVariant(
        dc.color_clear_mask, dc.depth_stencil, color_discard_mask, depth_stencil_discard);
    EndRenderPass();
    BeginRenderPassImpl(dc.framebuffer, renderpass, clear_values.data(), count);
}

bool Scheduler::DeferColorClear(const Framebuffer* framebuffer, u32 rt_slot,
                                const VkClearValue& value) {
    if (IsRenderPassActive()) {
        return false;
    }
    if (deferred_clear.framebuffer != nullptr && deferred_clear.framebuffer != framebuffer) {
        RealizeDeferredClear();
        EndRenderPass();
    }
    deferred_clear.framebuffer = framebuffer;
    deferred_clear.color_clear_mask |= 1u << rt_slot;
    deferred_clear.color_values[rt_slot] = value;
    return true;
}

bool Scheduler::DeferDepthStencilClear(const Framebuffer* framebuffer, const VkClearValue& value) {
    if (IsRenderPassActive()) {
        return false;
    }
    if (deferred_clear.framebuffer != nullptr && deferred_clear.framebuffer != framebuffer) {
        RealizeDeferredClear();
        EndRenderPass();
    }
    deferred_clear.framebuffer = framebuffer;
    deferred_clear.depth_stencil = true;
    deferred_clear.depth_stencil_value = value;
    return true;
}

void Scheduler::FlushDeferredClear() {
    if (deferred_clear.framebuffer == nullptr) {
        return;
    }
    RealizeDeferredClear();
    EndRenderPass();
}

void Scheduler::RequestRenderpass(const Framebuffer* framebuffer) {
    if (deferred_clear.framebuffer == framebuffer) {
        RealizeDeferredClear();
        return;
    }
    const VkRenderPass renderpass = framebuffer->RenderPass();
    const VkFramebuffer framebuffer_handle = framebuffer->Handle();
    const VkExtent2D render_area = framebuffer->RenderArea();
    if (renderpass == state.renderpass && framebuffer_handle == state.framebuffer &&
        render_area.width == state.render_area.width &&
        render_area.height == state.render_area.height) {
        return;
    }
    EndRenderPass();
    BeginRenderPassImpl(framebuffer, renderpass, nullptr, 0);
}

bool Scheduler::UpdateGraphicsPipelineImpl(GraphicsPipeline* pipeline) {
    if (state.graphics_pipeline == pipeline) {
        if (pipeline && pipeline->UsesExtendedDynamicState() &&
            state.needs_state_enable_refresh) {
            state_tracker.InvalidateStateEnableFlag();
            state.needs_state_enable_refresh = false;
        }
        return false;
    }

    state.graphics_pipeline = pipeline;

    if (!pipeline) {
        return true;
    }

    if (!pipeline->UsesExtendedDynamicState()) {
        state.needs_state_enable_refresh = true;
    } else if (state.needs_state_enable_refresh) {
        state_tracker.InvalidateStateEnableFlag();
        state.needs_state_enable_refresh = false;
    }

    return true;
}

void Scheduler::WorkerThread(std::stop_token stop_token) {
    Common::SetCurrentThreadName("VulkanWorker");
    Common::SetCurrentThreadPriority(Common::ThreadPriority::Critical);
    Common::SetCurrentThreadToPerformanceCores();

    const auto TryPopQueue{[this](auto& work) -> bool {
        if (work_queue.empty()) {
            return false;
        }

        work = std::move(work_queue.front());
        work_queue.pop();
        event_cv.notify_all();
        return true;
    }};

    u64 last_compute_bind_report{};
    while (!stop_token.stop_requested()) {
        std::unique_ptr<CommandChunk> work;

        {
            std::unique_lock lk{queue_mutex};

            event_cv.wait(lk, stop_token, [&] {
                worker_waiting = !TryPopQueue(work);
                return !worker_waiting;
            });
            worker_waiting = false;

            if (stop_token.stop_requested()) {
                break;
            }

            void(std::exchange(lk, std::unique_lock{execution_mutex}));

            const bool has_submit = work->HasSubmit();
            work->ExecuteAll(current_cmdbuf, *this);

            if (has_submit) {
                AllocateWorkerCommandBuffer();
            }
        }

        if (worker_compute_binding.requests - last_compute_bind_report >= 16'384 &&
            VideoCommon::Nx2Profile::Enabled()) {
            last_compute_bind_report = worker_compute_binding.requests;
            LOG_INFO(Render_Vulkan, "Compute pipeline binds reused: {} of {}",
                     worker_compute_binding.reused, worker_compute_binding.requests);
        }

        {
            std::scoped_lock rl{reserve_mutex};

            chunk_reserve.emplace_back(std::move(work));
        }
    }
    if (VideoCommon::Nx2Profile::Enabled()) {
        LOG_INFO(Render_Vulkan, "Compute pipeline binds reused: {} of {}",
                 worker_compute_binding.reused, worker_compute_binding.requests);
    }
}

void Scheduler::AllocateWorkerCommandBuffer() {
    static const bool reuse_compute_bindings = [] {
        const char* value = std::getenv("EDEN_VK_COMPUTE_BIND_CACHE");
        return value == nullptr || value[0] != '0';
    }();
    current_cmdbuf = vk::CommandBuffer(command_pool->Commit(), device.GetDispatchLoader(),
                                       reuse_compute_bindings ? &worker_compute_binding : nullptr);
    current_cmdbuf.Begin({
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .pNext = nullptr,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        .pInheritanceInfo = nullptr,
    });
    if (pass_timer) [[unlikely]] {
        pass_timer->Begin(current_cmdbuf);
    }
    current_upload_cmdbuf = {};
}

vk::CommandBuffer Scheduler::EnsureUploadCommandBuffer() {
    if (*current_upload_cmdbuf == VK_NULL_HANDLE) {
        static constexpr VkMemoryBarrier READ_BARRIER{
            .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
            .pNext = nullptr,
            .srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        };
        current_upload_cmdbuf =
            vk::CommandBuffer(command_pool->Commit(), device.GetDispatchLoader());
        current_upload_cmdbuf.Begin({
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .pNext = nullptr,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
            .pInheritanceInfo = nullptr,
        });
        current_upload_cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                              VK_PIPELINE_STAGE_TRANSFER_BIT, 0, READ_BARRIER);
    }
    return current_upload_cmdbuf;
}

u64 Scheduler::SubmitExecution(VkSemaphore signal_semaphore, VkSemaphore wait_semaphore) {
    if (Nx2Sync::HostImportChunks()) {
        master_semaphore->HostImportWarmup().Close();
    }
    if (uploads_pending) {
        FlushUploads();
    }
    EndPendingOperations();
    InvalidateState();
    draws_since_submit = 0;

    const u64 signal_value = master_semaphore->NextTick();
    Record([signal_semaphore, wait_semaphore, signal_value, this](vk::CommandBuffer cmdbuf) {
        if (*current_upload_cmdbuf != VK_NULL_HANDLE) {
            static constexpr VkMemoryBarrier WRITE_BARRIER{
                .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                .pNext = nullptr,
                .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
            };
            current_upload_cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT,
                                                  VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0,
                                                  WRITE_BARRIER);
            current_upload_cmdbuf.End();
        }
        if (pass_timer) [[unlikely]] {
            pass_timer->End(cmdbuf);
        }
        cmdbuf.End();

        if (on_submit) {
            on_submit();
        }

        VkResult result;
        {
            std::scoped_lock lock{submit_mutex};
            result = master_semaphore->SubmitQueue(cmdbuf, current_upload_cmdbuf, signal_semaphore,
                                                   wait_semaphore, signal_value);
        }
        if (result == VK_SUCCESS) {
            if (GPU::Logging::IsActive() &&
                Settings::values.gpu_log_vulkan_calls.GetValue()) {
                GPU::Logging::GPULogger::GetInstance().LogVulkanCall(
                    "vkQueueSubmit", "", VK_SUCCESS);
            }
            return;
        }
        LOG_CRITICAL(Render_Vulkan, "Submitting GPU tick {} failed: {}", signal_value,
                     string_VkResult(result));
        if (result == VK_ERROR_DEVICE_LOST) {
            device.ReportLoss();
        }
        vk::Check(result);
    });
    commands_pending = false;
    chunk->MarkSubmit();
    DispatchWork();
    submitted_ticks.AdvanceAtLeast(master_semaphore->CurrentTick());
    deferred_flush_tick.store(0, std::memory_order_release);
    return signal_value;
}

void Scheduler::AllocateNewContext() {
}

void Scheduler::InvalidateState() {
    ++recording_epoch;
    state.graphics_pipeline = nullptr;
    state.rescaling_defined = false;
    state.descriptor_buffer_bound = false;
    state_tracker.InvalidateCommandBufferState();
}

void Scheduler::EndPendingOperations() {
    query_cache->CounterClose(VideoCommon::QueryType::ZPassPixelCount64);
    EndRenderPass();
}

void Scheduler::EndRenderPass()
    {
        RealizeDeferredClear();
        if (!state.renderpass) {
            return;
        }
        ++recording_epoch;
        ++render_pass_serial;
        fragment_barrier.Reset();
        render_pass_has_stores = false;
        render_pass_depth_written = false;
        const bool emit_xfb_barrier =
            device.IsExtTransformFeedbackSupported() && std::exchange(render_pass_used_xfb, false);
        const VkPipelineStageFlags wfi_stages = std::exchange(deferred_wfi_stages, 0);
        if (wfi_stages != 0) {
            storage_writes_unordered = false;
        }

        query_cache->CounterClose(VideoCommon::QueryType::StreamingByteCount);

        if (GPU::Logging::IsActive() &&
            Settings::values.gpu_log_vulkan_calls.GetValue()) {
            GPU::Logging::GPULogger::GetInstance().LogRenderPassEnd();
        }

        query_cache->CounterEnable(VideoCommon::QueryType::ZPassPixelCount64, false);
        query_cache->NotifySegment(false);

        Record([this, num_images = num_renderpass_images,
                images = renderpass_images,
                ranges = renderpass_image_ranges,
                emit_xfb_barrier,
                wfi_stages](vk::CommandBuffer cmdbuf) {
            const EndRenderPassBarriers built = BuildEndRenderPassBarriers(num_images, images, ranges);
            cmdbuf.EndRenderPass();
            if (pass_timer) [[unlikely]] {
                pass_timer->PassEnd(cmdbuf);
            }
            if (built.count != 0) {
                cmdbuf.PipelineBarrier(built.src_stages, vk::PIPELINE_STAGE_GRAPHICS_COMPUTE, 0,
                                       nullptr, nullptr, vk::Span(built.barriers.data(), built.count));
            }
            if (emit_xfb_barrier) {
                static constexpr VkMemoryBarrier XFB_OUTPUT_BARRIER{
                    .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                    .pNext = nullptr,
                    .srcAccessMask = VK_ACCESS_TRANSFORM_FEEDBACK_WRITE_BIT_EXT,
                    .dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT,
                };
                cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFORM_FEEDBACK_BIT_EXT,
                                       VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                                       0, XFB_OUTPUT_BARRIER);
            }
            if (wfi_stages != 0) {
                static constexpr VkMemoryBarrier WFI_BARRIER{
                    .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                    .pNext = nullptr,
                    .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
                    .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                };
                cmdbuf.PipelineBarrier(wfi_stages, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, WFI_BARRIER);
            }
        });

        state.renderpass = VkRenderPass{};
        num_renderpass_images = 0;
        ++pass_epoch;
        if (pass_held) {
            ReleasePass();
        }
    }

void Scheduler::AcquireNewChunk() {
    chunk = TakeReserveChunk();
}

std::unique_ptr<Scheduler::CommandChunk> Scheduler::TakeReserveChunk() {
    std::scoped_lock rl{reserve_mutex};

    if (chunk_reserve.empty()) {
        return std::make_unique<CommandChunk>();
    }
    std::unique_ptr<CommandChunk> reserved = std::move(chunk_reserve.back());
    chunk_reserve.pop_back();
    return reserved;
}

namespace {
bool PassHoldEnabled() {
    static const bool enabled = [] {
        const char* value = std::getenv("EDEN_NX2_MESH_HOIST");
        return value == nullptr || value[0] != '0';
    }();
    return enabled;
}
}

void Scheduler::HoldPass() {
    if (!PassHoldEnabled() || device.IsExtMeshShaderSupported()) {
        return;
    }
    if (pass_held) {
        ReleasePass();
    }
    if (uploads_pending) {
        FlushUploads();
    }
    if (!chunk->Empty()) {
        before_pass_chunks.push_back(std::move(chunk));
        AcquireNewChunk();
    }
    pass_held = true;
}

bool Scheduler::HoldFullPassChunk() {
    static constexpr size_t MaxHeldPassChunks = 8;
    if (pass_chunks.size() >= MaxHeldPassChunks) {
        ReleasePass();
        return false;
    }
    pass_chunks.push_back(std::move(chunk));
    AcquireNewChunk();
    return true;
}

void Scheduler::ReleasePass() {
    pass_held = false;
    if (!chunk->Empty()) {
        pass_chunks.push_back(std::move(chunk));
    }
    const auto barrier_chunk = [this](VkAccessFlags src_access, VkAccessFlags dst_access,
                                      VkPipelineStageFlags src_stages,
                                      VkPipelineStageFlags dst_stages) {
        std::unique_ptr<CommandChunk> barrier = TakeReserveChunk();
        auto command = [src_access, dst_access, src_stages, dst_stages](vk::CommandBuffer cmdbuf) {
            const VkMemoryBarrier memory_barrier{
                .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                .pNext = nullptr,
                .srcAccessMask = src_access,
                .dstAccessMask = dst_access,
            };
            cmdbuf.PipelineBarrier(src_stages, dst_stages, 0, memory_barrier);
        };
        (void)barrier->Record<true>(command);
        return barrier;
    };
    std::vector<std::unique_ptr<CommandChunk>> pre_pass;
    bool any_stage = false;
    bool any_compute = false;
    constexpr size_t upload_stage = static_cast<size_t>(PrePassStage::Upload);
    if (!pre_pass_chunks[upload_stage].empty()) {
        pre_pass.push_back(barrier_chunk(
            VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
            VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
            vk::PIPELINE_STAGE_GRAPHICS_COMPUTE_TRANSFER, VK_PIPELINE_STAGE_TRANSFER_BIT));
        for (auto& held : pre_pass_chunks[upload_stage]) {
            pre_pass.push_back(std::move(held));
        }
        pre_pass_chunks[upload_stage].clear();
        any_stage = true;
    }
    for (size_t stage = upload_stage + 1; stage < pre_pass_chunks.size(); ++stage) {
        auto& chunks = pre_pass_chunks[stage];
        if (chunks.empty()) {
            continue;
        }
        if (!any_compute) {
            pre_pass.push_back(barrier_chunk(
                VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                vk::PIPELINE_STAGE_GRAPHICS_COMPUTE_TRANSFER, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT));
        } else {
            pre_pass.push_back(barrier_chunk(
                VK_ACCESS_SHADER_WRITE_BIT,
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT |
                    VK_ACCESS_HOST_READ_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT |
                    VK_PIPELINE_STAGE_HOST_BIT));
        }
        any_stage = true;
        any_compute = true;
        for (auto& held : chunks) {
            pre_pass.push_back(std::move(held));
        }
        chunks.clear();
    }
    if (any_stage && pass_timer) [[unlikely]] {
        std::unique_ptr<CommandChunk> mark = TakeReserveChunk();
        auto command = [this](vk::CommandBuffer cmdbuf) {
            pass_timer->Category(cmdbuf, GpuTime::MeshPrepass);
        };
        (void)mark->Record<true>(command);
        pre_pass.insert(pre_pass.begin(), std::move(mark));
    }
    if (any_stage) {
        pre_pass.push_back(barrier_chunk(
            VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            vk::PIPELINE_STAGE_GRAPHICS_COMPUTE));
    }
    bool wake;
    {
        std::scoped_lock ql{queue_mutex};
        for (auto* list : {&before_pass_chunks, &pre_pass, &pass_chunks}) {
            for (auto& held : *list) {
                work_queue.push(std::move(held));
            }
            list->clear();
        }
        wake = worker_waiting;
    }
    if (wake) {
        event_cv.notify_all();
    }
    if (!chunk) {
        AcquireNewChunk();
    }
}

}
