// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2019 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdlib>
#include <functional>
#include <memory>
#include <thread>
#include <utility>
#include <queue>
#include <span>

#include "common/alignment.h"
#include "common/common_types.h"
#include "common/polyfill_thread.h"
#include "common/progress_counter.h"
#include "common/settings.h"
#include "video_core/gpu_split.h"
#include "video_core/nx2_gpu_side.h"
#include "video_core/renderer_vulkan/fragment_barrier_state.h"
#include "video_core/renderer_vulkan/vk_master_semaphore.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace VideoCommon {
template <typename Trait>
class QueryCacheBase;
}

namespace Vulkan {

class GpuPassTimer;
enum class GpuTime : u32;

class CommandPool;
class Device;
class Framebuffer;
class GraphicsPipeline;
class StateTracker;
class UploadBatch;

struct QueryCacheParams;

class Scheduler {
public:

    explicit Scheduler(const Device& device, StateTracker& state_tracker);
    ~Scheduler();

    u64 Flush(VkSemaphore signal_semaphore = {}, VkSemaphore wait_semaphore = {});

    void Finish(VkSemaphore signal_semaphore = {}, VkSemaphore wait_semaphore = {});

    bool DeferFlush();
    bool DeferListCopyFlush();
    void FlushDeferred();
    bool WaitSubmitted(u64 tick);
    [[nodiscard]] bool IsSubmitted(u64 tick) const noexcept {
        return tick < submitted_ticks.Value();
    }

    [[nodiscard]] bool HasPendingCommands() const noexcept {
        return commands_pending || uploads_pending || deferred_clear.framebuffer != nullptr;
    }

    void NoteDraw() noexcept {
        ++draws_since_submit;
    }
    [[nodiscard]] u32 DrawsSinceSubmit() const noexcept {
        return draws_since_submit;
    }
    [[nodiscard]] bool GpuCaughtUp() {
        master_semaphore->Refresh();
        return master_semaphore->KnownGpuTick() + 1 >= master_semaphore->CurrentTick();
    }

    void WaitWorker();

    void DispatchWork();

    void RequestRenderpass(const Framebuffer* framebuffer);

    bool DeferColorClear(const Framebuffer* framebuffer, u32 rt_slot, const VkClearValue& value);

    bool DeferDepthStencilClear(const Framebuffer* framebuffer, const VkClearValue& value);

    void FlushDeferredClear();

    void RequestOutsideRenderPassOperationContext() {
        if (!state.renderpass && deferred_clear.framebuffer == nullptr) {
            return;
        }
        EndRenderPass();
    }

    void DeferFragmentBarrier() {
        fragment_barrier.Defer(state.renderpass != VK_NULL_HANDLE);
    }

    bool HasFragmentBarrier() const {
        return fragment_barrier.Pending();
    }

    void NoteRenderPassStores() {
        render_pass_has_stores = true;
        storage_writes_unordered = true;
    }

    void NoteTransformFeedback() noexcept {
        render_pass_used_xfb = true;
    }

    bool StorageWritesUnordered() const {
        return storage_writes_unordered;
    }

    void NoteStorageWritesOrdered() {
        storage_writes_unordered = false;
    }

    void NoteDepthStencilWrite() {
        render_pass_depth_written = true;
    }

    [[nodiscard]] bool RenderPassWroteDepthStencil() const {
        return render_pass_depth_written;
    }

    bool RenderPassHasStores() const {
        return render_pass_has_stores;
    }

    void NoteComputeWrites() {
        compute_writes_pending = true;
    }

    void DeferWaitForIdle(VkPipelineStageFlags stages) {
        deferred_wfi_stages |= stages;
    }

    [[nodiscard]] bool HasDeferredWaitForIdle() const {
        return deferred_wfi_stages != 0;
    }

    bool IsRenderPassActive() const {
        return state.renderpass != VK_NULL_HANDLE;
    }

    [[nodiscard]] GraphicsPipeline* BoundGraphicsPipeline() const noexcept {
        return state.graphics_pipeline;
    }

    [[nodiscard]] u64 RenderPassSerial() const noexcept {
        return render_pass_serial;
    }

    bool UpdateGraphicsPipeline(GraphicsPipeline* pipeline) {
        if (state.graphics_pipeline == pipeline && !state.needs_state_enable_refresh) [[likely]] {
            return false;
        }
        return UpdateGraphicsPipelineImpl(pipeline);
    }

    void SetGraphicsPipelineMissing(bool missing) {
        graphics_pipeline_missing = missing;
    }
    [[nodiscard]] bool GraphicsPipelineMissing() const {
        return graphics_pipeline_missing;
    }

    bool UpdateRescaling(bool is_rescaling) {
        if (state.rescaling_defined && is_rescaling == state.is_rescaling) [[likely]] {
            return false;
        }
        state.rescaling_defined = true;
        state.is_rescaling = is_rescaling;
        return true;
    }

    bool UpdateDescriptorBufferChunk(u32 descriptor_chunk) {
        if (state.descriptor_buffer_bound && descriptor_chunk == state.descriptor_buffer_chunk)
            [[likely]] {
            return false;
        }
        state.descriptor_buffer_bound = true;
        state.descriptor_buffer_chunk = descriptor_chunk;
        return true;
    }

    void InvalidateDescriptorBuffer() {
        state.descriptor_buffer_bound = false;
        state.rescaling_defined = false;
    }

    void InvalidateRescaling() noexcept {
        state.rescaling_defined = false;
    }

    void InvalidateState();

    void SetQueryCache(VideoCommon::QueryCacheBase<QueryCacheParams>& query_cache_) {
        query_cache = &query_cache_;
    }

    void RegisterOnSubmit(std::function<void()>&& func) {
        on_submit = std::move(func);
    }

    void RecordUpload(VkBuffer src, VkBuffer dst, std::span<const VkBufferCopy> copies);

    template <typename T>
        requires std::is_invocable_v<T, vk::CommandBuffer, vk::CommandBuffer>
    void RecordWithUploadBuffer(T&& command) {
        commands_pending = true;
        if (VideoCommon::GpuSplit::check_owner) [[unlikely]] {
            VideoCommon::GpuSplit::CheckOwner("Scheduler::Record");
        }
        if (uploads_pending) {
            FlushUploads();
        }
        if (chunk->Record(command)) {
            return;
        }
        if (pass_held && HoldFullPassChunk()) {
            (void)chunk->Record(command);
            return;
        }
        DispatchWork();
        (void)chunk->Record(command);
    }

    [[nodiscard]] bool CanHoistUpload() const {
        return pass_held && state.renderpass != VK_NULL_HANDLE &&
               deferred_clear.framebuffer == nullptr;
    }

    [[nodiscard]] u64 PassEpoch() const noexcept {
        return pass_epoch;
    }

    [[nodiscard]] bool CanRecordBeforeRenderPass(VkFramebuffer framebuffer) const {
        return pass_held && state.renderpass != VK_NULL_HANDLE &&
               state.framebuffer == framebuffer && !render_pass_has_stores &&
               deferred_clear.framebuffer == nullptr;
    }

    enum class PrePassStage : u32 {
        Upload = 0,
        Task = 1,
        Distribution = 2,
        Mesh = 3,
    };

    void MarkGpuTime(GpuTime category);

    struct GpuTimeScope {
        Scheduler* scheduler{};
        ~GpuTimeScope();
    };
    [[nodiscard]] GpuTimeScope ScopedGpuTime(GpuTime category) {
        if (!pass_timer) {
            return {};
        }
        MarkGpuTime(category);
        return {this};
    }

    template <typename T>
        requires std::is_invocable_v<T, vk::CommandBuffer>
    void RecordBeforeRenderPass(PrePassStage stage, T&& c) {
        auto& chunks = pre_pass_chunks[static_cast<size_t>(stage)];
        if (chunks.empty() || !chunks.back()->Record<true>(c)) {
            chunks.push_back(TakeReserveChunk());
            (void)chunks.back()->Record<true>(c);
        }
    }

    template <typename T>
        requires std::is_invocable_v<T, vk::CommandBuffer>
    void Record(T&& c) {
        commands_pending = true;
        static constexpr bool direct_command = true;
        if (direct_command) {
            if (VideoCommon::GpuSplit::check_owner) [[unlikely]] {
                VideoCommon::GpuSplit::CheckOwner("Scheduler::Record");
            }
            if (uploads_pending) {
                FlushUploads();
            }
            if (chunk->Record<true>(c)) {
                return;
            }
            if (pass_held && HoldFullPassChunk()) {
                (void)chunk->Record<true>(c);
                return;
            }
            DispatchWork();
            (void)chunk->Record<true>(c);
            return;
        }
        this->RecordWithUploadBuffer(
            [command = std::move(c)](vk::CommandBuffer cmdbuf, vk::CommandBuffer) {
                command(cmdbuf);
            });
    }

    template <typename T>
        requires std::is_invocable_v<T, vk::CommandBuffer>
    void RecordState(T&& command) {
        commands_pending = true;
        if (!VideoCommon::Nx2GpuSide::On(VideoCommon::Nx2GpuSide::Opt::CopyBatch)) {
            Record(std::forward<T>(command));
            return;
        }
        if (VideoCommon::GpuSplit::check_owner) {
            VideoCommon::GpuSplit::CheckOwner("Scheduler::RecordState");
        }
        if (!chunk->Record<true>(command)) {
            if (pass_held && HoldFullPassChunk()) {
                (void)chunk->Record<true>(command);
                return;
            }
            DispatchWork();
            (void)chunk->Record<true>(command);
        }
    }

    [[nodiscard]] bool WaitForSubmission(u64 tick) const {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{20};
        while (tick >= master_semaphore->CurrentTick()) {
            if (std::chrono::steady_clock::now() >= deadline) {
                return false;
            }
            std::this_thread::sleep_for(std::chrono::microseconds{100});
        }
        return true;
    }

    [[nodiscard]] u64 CurrentTick() const noexcept {
        return master_semaphore->CurrentTick();
    }

    [[nodiscard]] u64 RecordingEpoch() const noexcept {
        return recording_epoch;
    }

    [[nodiscard]] bool IsFree(u64 tick) const noexcept {
        return master_semaphore->IsFree(tick);
    }

    void Wait(u64 tick, double target_fps = 0.0, bool may_flush = true) {
        vk::Check(TryWait(tick, target_fps, may_flush));
    }

    [[nodiscard]] VkResult TryWait(u64 tick, double target_fps = 0.0, bool may_flush = true) {
        auto& split = VideoCommon::GpuSplit::Get();
        if (tick > 0 && !VideoCommon::GpuSplit::OnBackThread() && split.BackRunning()) {
            if (!WaitSubmitted(tick) && !split.BackRunning() &&
                tick >= master_semaphore->CurrentTick()) {
                if (const VkResult result = FlushForWait(tick); result != VK_SUCCESS) {
                    return result;
                }
            }
            if (const VkResult result = master_semaphore->TryWait(tick); result != VK_SUCCESS) {
                return result;
            }
        } else if (tick > 0 && (may_flush || WaitForSubmission(tick))) {
            if (tick >= master_semaphore->CurrentTick()) {
                if (const VkResult result = FlushForWait(tick); result != VK_SUCCESS) {
                    return result;
                }
            }
            if (const VkResult result = master_semaphore->TryWait(tick); result != VK_SUCCESS) {
                return result;
            }
        }
        if (Settings::values.use_speed_limit.GetValue() && target_fps > 0.0) {
            auto now = std::chrono::steady_clock::now();
            if (last_target_fps != target_fps) {
                frame_interval = std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(1.0 / target_fps));
                max_frame_count = static_cast<int>(0.1 * target_fps);
                last_target_fps = target_fps;
                frame_counter = 0;
                start_time = now;
            }
            frame_counter++;
            auto target_time = start_time + frame_interval * frame_counter;
            if (target_time >= now) {
                constexpr auto spin_tail = std::chrono::milliseconds(1);
                auto sleep_time = target_time - now;
                if (sleep_time > spin_tail * 2) {
                    std::this_thread::sleep_for(sleep_time - spin_tail);
                }
                while (std::chrono::steady_clock::now() < target_time) {
                    std::this_thread::yield();
                }
            } else if (frame_counter > max_frame_count) {
                frame_counter = 0;
                start_time = now;
            }
        }
        return VK_SUCCESS;
    }

    [[nodiscard]] MasterSemaphore& GetMasterSemaphore() const noexcept {
        return *master_semaphore;
    }

    std::mutex submit_mutex;

private:
    [[nodiscard]] VkResult FlushForWait(u64 tick);

    std::chrono::steady_clock::time_point last_flush{};
    std::atomic<u64> deferred_flush_tick{};
    bool commands_pending{};
    Common::ProgressCounter submitted_ticks;

    class Command {
    public:
        virtual ~Command() = default;

        virtual void Execute(vk::CommandBuffer cmdbuf, Scheduler& scheduler) const = 0;

        Command* GetNext() const {
            return next;
        }

        void SetNext(Command* next_) {
            next = next_;
        }

    private:
        Command* next = nullptr;
    };

    template <typename T, bool SingleBuffer>
    class TypedCommand final : public Command {
    public:
        explicit TypedCommand(T&& command_) : command{std::move(command_)} {}
        ~TypedCommand() override = default;

        TypedCommand(TypedCommand&&) = delete;
        TypedCommand& operator=(TypedCommand&&) = delete;

        void Execute(vk::CommandBuffer cmdbuf, Scheduler& scheduler) const override {
            if constexpr (SingleBuffer) {
                command(cmdbuf);
            } else {
                command(cmdbuf, scheduler.EnsureUploadCommandBuffer());
            }
        }

    private:
        T command;
    };

    class CommandChunk final {
    public:
        void ExecuteAll(vk::CommandBuffer cmdbuf, Scheduler& scheduler);

        template <bool SingleBuffer = false, typename T>
        bool Record(T& command) {
            using FuncType = TypedCommand<T, SingleBuffer>;
            static_assert(sizeof(FuncType) < sizeof(data), "Lambda is too large");

            command_offset = Common::AlignUp(command_offset, alignof(FuncType));
            if (command_offset > sizeof(data) - sizeof(FuncType)) {
                return false;
            }
            Command* const current_last = last;
            last = new (data.data() + command_offset) FuncType(std::move(command));

            if (current_last) {
                current_last->SetNext(last);
            } else {
                first = last;
            }
            command_offset += sizeof(FuncType);
            return true;
        }

        void MarkSubmit() {
            submit = true;
        }

        bool Empty() const {
            return command_offset == 0;
        }

        bool HasSubmit() const {
            return submit;
        }

    private:
        Command* first = nullptr;
        Command* last = nullptr;

        size_t command_offset = 0;
        bool submit = false;
        alignas(std::max_align_t) std::array<u8, 0x8000> data{};
    };

    u64 render_pass_serial{};
    struct State {
        VkRenderPass renderpass{};
        VkFramebuffer framebuffer{};
        VkExtent2D render_area = {0, 0};
        GraphicsPipeline* graphics_pipeline = nullptr;
        bool is_rescaling = false;
        bool rescaling_defined = false;
        bool needs_state_enable_refresh = false;
        u32 descriptor_buffer_chunk = 0;
        bool descriptor_buffer_bound = false;
    };

    struct DeferredClear {
        const Framebuffer* framebuffer = nullptr;
        u32 color_clear_mask = 0;
        std::array<VkClearValue, 8> color_values{};
        bool depth_stencil = false;
        VkClearValue depth_stencil_value{};
    };

    void BeginRenderPassImpl(const Framebuffer* framebuffer, VkRenderPass renderpass,
                             const VkClearValue* clear_values, u32 clear_value_count);

    bool UpdateGraphicsPipelineImpl(GraphicsPipeline* pipeline);

    void RealizeDeferredClear();

    void WorkerThread(std::stop_token stop_token);

    void AllocateWorkerCommandBuffer();

    vk::CommandBuffer EnsureUploadCommandBuffer();

    u64 SubmitExecution(VkSemaphore signal_semaphore, VkSemaphore wait_semaphore);

    void AllocateNewContext();

    void EndPendingOperations();

    void EndRenderPass();

    void AcquireNewChunk();

    std::unique_ptr<CommandChunk> TakeReserveChunk();

    bool pass_held{};
    std::vector<std::unique_ptr<CommandChunk>> before_pass_chunks;
    std::array<std::vector<std::unique_ptr<CommandChunk>>, 4> pre_pass_chunks;
    u64 pass_epoch{1};
    std::vector<std::unique_ptr<CommandChunk>> pass_chunks;
    void HoldPass();
    bool HoldFullPassChunk();
    void ReleasePass();

    const Device& device;
    StateTracker& state_tracker;

    std::unique_ptr<MasterSemaphore> master_semaphore;

private:
    FragmentBarrierState fragment_barrier;
    bool render_pass_has_stores{};
    bool render_pass_used_xfb{};
    bool storage_writes_unordered{};
    bool render_pass_depth_written{};
    VkPipelineStageFlags deferred_wfi_stages{};
    bool compute_writes_pending{};
    bool graphics_pipeline_missing{};
    std::unique_ptr<CommandPool> command_pool;
    std::unique_ptr<UploadBatch> upload_batch;
    bool uploads_pending{};
    void FlushUploads();

    VideoCommon::QueryCacheBase<QueryCacheParams>* query_cache = nullptr;

    vk::CommandBuffer::ComputeBinding worker_compute_binding;
    vk::CommandBuffer current_cmdbuf{};
    vk::CommandBuffer current_upload_cmdbuf{};

    DeferredClear deferred_clear;

    std::unique_ptr<CommandChunk> chunk;
    std::function<void()> on_submit;
    std::unique_ptr<GpuPassTimer> pass_timer;

    State state;
    u64 recording_epoch = 0;
    u32 draws_since_submit = 0;

    u32 num_renderpass_images = 0;
    std::array<VkImage, 9> renderpass_images{};
    std::array<VkImageSubresourceRange, 9> renderpass_image_ranges{};

    std::queue<std::unique_ptr<CommandChunk>> work_queue;
    std::vector<std::unique_ptr<CommandChunk>> chunk_reserve;
    std::mutex execution_mutex;
    std::mutex reserve_mutex;
    std::mutex queue_mutex;
    std::condition_variable_any event_cv;
    bool worker_waiting{};
    std::jthread worker_thread;

    std::chrono::steady_clock::duration frame_interval{};
    std::chrono::steady_clock::time_point start_time{};
    double last_target_fps{};
    u64 max_frame_count{};
    u64 frame_counter{};
};

}
