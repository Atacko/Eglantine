// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2019 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdlib>
#include <thread>
#if defined(ARCHITECTURE_x86_64)
#include <immintrin.h>
#endif

#include "common/assert.h"
#include "common/logging.h"
#include "common/scope_exit.h"
#include "common/settings.h"
#include "common/thread.h"
#include "core/core.h"
#include "core/det_mode.h"
#include "core/frontend/graphics_context.h"
#include "video_core/control/scheduler.h"
#include "video_core/dma_pusher.h"
#include "video_core/gpu.h"
#include "video_core/gpu_thread.h"
#include "video_core/gpu_split.h"
#include "video_core/nx2_hazard.h"
#include "video_core/nx2_job_stats.h"
#include "video_core/nx2_timeline.h"
#include "video_core/nx2.h"
#include "video_core/nx2_perf.h"
#include "video_core/nx2_profile.h"
#include "video_core/host1x/host1x.h"
#include "video_core/renderer_base.h"

namespace VideoCommon::GPUThread {

namespace {

template <typename StopToken>
void HoldForGpuLatency(const SubmitListCommand& list, const StopToken& stop_token) {
    const auto latency = Nx2GpuLatency::Latency();
    if (latency.count() <= 0 || !Nx2GpuLatency::Steady() ||
        !Tegra::g_nx2_ampere.load(std::memory_order_relaxed)) {
        return;
    }
    const auto until = list.submit_time + latency;
    for (auto now = std::chrono::steady_clock::now(); now < until;
         now = std::chrono::steady_clock::now()) {
        if (Nx2GpuLatency::GuestWaits() != list.guest_waits || stop_token.stop_requested()) {
            return;
        }
        if (until - now > std::chrono::microseconds{1500}) {
            std::this_thread::sleep_for(std::chrono::microseconds{500});
        } else {
            std::this_thread::yield();
        }
    }
}

void SignalCommand(SynchState& state, u64 fence, bool block) {
    state.signaled_fence.store(fence);
    if (block) {
        std::scoped_lock lk{state.write_lock};
        state.cv.notify_all();
    }
}

struct PendingWakeStats {
    u64 waits{}, by_push{}, by_latch{}, timeouts{}, stale{}, skipped{};
    std::array<u32, 24> latency{};
    u32 latency_samples{};
    s64 window_start_ns{};
};

void NotePendingLatchResume(PendingWakeStats& stats, s64 latch_ns) {
    const s64 us = (Tegra::Nx2PendingWake::NowNs() - latch_ns) / 1000;
    const size_t bucket = std::min<size_t>(
        us <= 0 ? 0 : static_cast<size_t>(std::bit_width(static_cast<u64>(us))),
        stats.latency.size() - 1);
    ++stats.latency[bucket];
    ++stats.latency_samples;
}

void ReportPendingWake(PendingWakeStats& stats) {
    const s64 now = Tegra::Nx2PendingWake::NowNs();
    if (stats.window_start_ns == 0) {
        stats.window_start_ns = now;
        return;
    }
    if (now - stats.window_start_ns < 1'000'000'000) {
        return;
    }
    u64 p50_us = 0;
    for (u32 k = 0, seen = 0; k < stats.latency.size() && stats.latency_samples != 0; ++k) {
        seen += stats.latency[k];
        if (seen * 2 >= stats.latency_samples) {
            p50_us = u64{1} << k;
            break;
        }
    }
    LOG_INFO(HW_GPU,
             "Nx2Perf pending_wake: {} sleeps/s ended by push {}, latch {}, timeout {}, stale {} "
             "({} skipped before the wait); latch to resume p50 under {} us ({} samples); "
             "{} resumed unmet so far",
             stats.waits, stats.by_push, stats.by_latch, stats.timeouts, stats.stale,
             stats.skipped, p50_us, stats.latency_samples,
             Tegra::Nx2PendingWake::verify_unmet.load(std::memory_order_relaxed));
    stats = {};
    stats.window_start_ns = now;
}

void PendingWakeSleep(PendingWakeStats& stats, u64 push_seen, u64 latch_seen) {
    namespace Wake = Tegra::Nx2PendingWake;
    namespace Profile = VideoCommon::Nx2Profile;
    Wake::wake_event.Reset();
    Wake::wake_reasons.store(0, std::memory_order_relaxed);
    Wake::front_sleeping.store(true, std::memory_order_seq_cst);
    u32 reason = 0;
    if (Wake::push_seq.load(std::memory_order_seq_cst) != push_seen) {
        reason |= Wake::ByPush;
    }
    if (Wake::latch_seq.load(std::memory_order_seq_cst) != latch_seen) {
        reason |= Wake::ByLatch;
    }
    const bool skipped = reason != 0;
    bool woke = skipped;
    if (!skipped) {
        static constexpr bool short_wait = true;
        const auto timeout = std::chrono::microseconds{short_wait ? 100 : 1000};
        woke = Wake::wake_event.WaitFor(timeout);
        reason = woke ? Wake::wake_reasons.load(std::memory_order_relaxed) : 0;
    }
    Wake::front_sleeping.store(false, std::memory_order_seq_cst);
    Wake::verify_resume = reason != 0 && VideoCommon::Nx2Perf::Verify();

    const bool by_push = (reason & Wake::ByPush) != 0;
    const bool by_latch = !by_push && (reason & Wake::ByLatch) != 0;
    ++stats.waits;
    stats.by_push += by_push ? 1 : 0;
    stats.by_latch += by_latch ? 1 : 0;
    stats.timeouts += woke ? 0 : 1;
    stats.stale += woke && reason == 0 ? 1 : 0;
    stats.skipped += skipped ? 1 : 0;
    Profile::Add(Profile::Counter::PendingWaits, 1);
    Profile::Add(Profile::Counter::PendingWakePush, by_push ? 1 : 0);
    Profile::Add(Profile::Counter::PendingWakeLatch, by_latch ? 1 : 0);
    Profile::Add(Profile::Counter::PendingWakeTimeout, woke ? 0 : 1);
    if (VideoCommon::Nx2Perf::Verify() || Profile::Enabled()) {
        ReportPendingWake(stats);
    }
}

}

ThreadManager::ThreadManager(Core::System& system_)
    : system{system_}
{}

ThreadManager::~ThreadManager() = default;

void ThreadManager::StartThread(VideoCore::RendererBase& renderer,
                                Core::Frontend::GraphicsContext& context,
                                Tegra::Control::Scheduler& scheduler,
                                std::function<void()> on_exit) {
    rasterizer = renderer.ReadRasterizer();
    thread = std::jthread([&, on_exit = std::move(on_exit)](std::stop_token stop_token) {
        SCOPE_EXIT {
            if (on_exit) {
                on_exit();
            }
            Core::Det::GpuThreadStopped();
        };
        Common::SetCurrentThreadName("GPU");
        Core::Det::SetThreadTag("gpu");
        VideoCommon::GpuSplit::MarkGpuThread();
        Common::SetCurrentThreadPriority(Common::ThreadPriority::Critical);
        Common::SetCurrentThreadToPerformanceCores();
        system.RegisterHostThread();

        auto current_context = context.Acquire();
        CommandDataContainer next;
        auto last_progress = std::chrono::steady_clock::now();
        namespace Profile = VideoCommon::Nx2Profile;
        auto& split = VideoCommon::GpuSplit::Get();
        const bool pending_wake = Tegra::Nx2PendingWake::On();
        PendingWakeStats pending_wake_stats;
        bool det_ran = false;
        const auto det_quiesce = [&] {
            if (det_ran) {
                det_ran = false;
                auto* const rasterizer_ptr = renderer.ReadRasterizer();
                const std::stop_token* const stop = &stop_token;
                split.Run([rasterizer_ptr, stop] { rasterizer_ptr->WaitAllFences(*stop); });
                return;
            }
            Core::Det::GpuQuiescent(scheduler.HasPendingChannels());
        };
        while (!stop_token.stop_requested() && !system.IsStopRequested()) {
            const bool det_gated = Core::Det::GpuGateArmed();
            if (det_gated && !Core::Det::GpuGateEnter(stop_token)) {
                break;
            }
            Profile::Report();
            split.MaybeStart(system);
            if (scheduler.HasPendingChannels()) {
                u64 push_seen{};
                u64 latch_seen{};
                s64 latch_ns_seen{};
                if (pending_wake) [[unlikely]] {
                    namespace Wake = Tegra::Nx2PendingWake;
                    push_seen = Wake::push_seq.load(std::memory_order_seq_cst);
                    latch_seen = Wake::latch_seq.load(std::memory_order_seq_cst);
                    latch_ns_seen = Wake::last_latch_ns.load(std::memory_order_relaxed);
                }
                {
                    Profile::Scope scope{Profile::Zone::ResumePending};
                    if (scheduler.ResumePending(system.GPU())) {
                        last_progress = std::chrono::steady_clock::now();
                        if (Core::Det::g_mode_requested) {
                            Core::Det::GpuNoteResume();
                        }
                        det_ran = true;
                        if (pending_wake) [[unlikely]] {
                            const s64 latch_ns = Tegra::Nx2PendingWake::last_latch_ns.exchange(
                                0, std::memory_order_relaxed);
                            if (latch_ns != 0) {
                                NotePendingLatchResume(pending_wake_stats, latch_ns);
                            }
                        }
                    } else if (pending_wake && latch_ns_seen != 0) [[unlikely]] {
                        Tegra::Nx2PendingWake::last_latch_ns.compare_exchange_strong(
                            latch_ns_seen, 0, std::memory_order_relaxed);
                    }
                }
                if (pending_wake) [[unlikely]] {
                    Tegra::Nx2PendingWake::verify_resume = false;
                }
                if (!state.queue.TryPop(next)) {
                    if (det_gated) {
                        det_quiesce();
                        continue;
                    }
                    Profile::Scope scope{Profile::Zone::PendingSleep};
                    if (std::chrono::steady_clock::now() - last_progress <
                        std::chrono::microseconds{100}) {
#if defined(ARCHITECTURE_x86_64)
                        for (int i = 0; i < 32; ++i) {
                            _mm_pause();
                        }
#endif
                        std::this_thread::yield();
                    } else if (pending_wake) [[unlikely]] {
                        PendingWakeSleep(pending_wake_stats, push_seen, latch_seen);
                    } else {
                        std::this_thread::sleep_for(std::chrono::milliseconds{1});
                    }
                    continue;
                }
            } else if (det_gated) {
                if (!state.queue.TryPop(next)) {
                    det_quiesce();
                    continue;
                }
            } else if (Core::Det::ModeEligible()) {
                if (!state.queue.TryPop(next)) {
                    std::this_thread::sleep_for(std::chrono::microseconds{200});
                    continue;
                }
            } else {
                Profile::Scope scope{Profile::Zone::Idle};
                state.queue.PopWait(next, stop_token);
            }
            if (stop_token.stop_requested() || system.IsStopRequested()) {
                break;
            }
            if (Core::Det::g_mode_requested) {
                Core::Det::GpuNotePop();
            }
            det_ran = true;
            if (!std::holds_alternative<GPUTickCommand>(next.data)) {
                last_progress = std::chrono::steady_clock::now();
            }
            if (const auto* list = std::get_if<SubmitListCommand>(&next.data);
                list != nullptr && !next.block) {
                HoldForGpuLatency(*list, stop_token);
            }
            if (split.Active()) {
                auto* const rasterizer_ptr = renderer.ReadRasterizer();
                if (auto* submit_list = std::get_if<SubmitListCommand>(&next.data)) {
                    Profile::Scope scope{Profile::Zone::Push};
                    if (VideoCommon::Nx2Hazard::Enabled()) {
                        split.Defer([epoch = submit_list->epoch] {
                            VideoCommon::Nx2Hazard::SetListEpoch(epoch);
                        }, VideoCommon::GpuSplit::AcquireKnownReleaseEnabled()
                               ? VideoCommon::GpuSplit::Effect::None
                               : VideoCommon::GpuSplit::Effect::Unknown,
                            VideoCommon::GpuSplit::FastDrawNeutral);
                    }
                    const u64 timeline_seq = submit_list->timeline_seq;
                    scheduler.Push(system.GPU(), submit_list->channel, std::move(submit_list->entries));
                    if (timeline_seq != 0) {
                        VideoCommon::Nx2Timeline::OnFront(timeline_seq);
                        split.Defer([timeline_seq] { VideoCommon::Nx2Timeline::OnBack(timeline_seq); },
                                    VideoCommon::GpuSplit::AcquireKnownReleaseEnabled()
                                        ? VideoCommon::GpuSplit::Effect::None
                                        : VideoCommon::GpuSplit::Effect::Unknown,
                                    VideoCommon::GpuSplit::FastDrawNeutral);
                    }
                } else if (std::holds_alternative<GPUTickCommand>(next.data)) {
                    split.Defer([gpu = &system.GPU()] { gpu->TickWork(); },
                                VideoCommon::GpuSplit::Effect::Unknown,
                                VideoCommon::GpuSplit::FastDrawNeutral);
                } else if (auto* run = std::get_if<RunCommand>(&next.data)) {
                    if (run->before_later_reads) {
                        const VideoCommon::Nx2JobStats::Timer drain_timer{
                            VideoCommon::Nx2JobStats::Kind::FrontDrain};
                        split.DeferFunction(std::move(run->func));
                        split.Drain(VideoCommon::DrainSite::Map);
                    } else {
                        split.DeferFunction(std::move(run->func));
                    }
                } else if (const auto* flush = std::get_if<FlushRegionCommand>(&next.data)) {
                    split.Defer([rasterizer_ptr, addr = flush->addr, size = flush->size] {
                        rasterizer_ptr->FlushRegion(addr, size);
                    }, VideoCommon::GpuSplit::Effect::Unknown,
                        VideoCommon::GpuSplit::FastDrawNeutral);
                } else if (const auto* invalidate = std::get_if<InvalidateRegionCommand>(&next.data)) {
                    split.Defer(
                        [rasterizer_ptr, addr = invalidate->addr, size = invalidate->size] {
                            rasterizer_ptr->OnCacheInvalidation(addr, size);
                        },
                        VideoCommon::GpuSplit::Effect::None,
                        VideoCommon::GpuSplit::FastDrawNeutral);
                    if (VideoCommon::Nx2Perf::On(VideoCommon::Nx2Perf::Opt::MacroReadWriterSet)) {
                        split.NoteDeviceRange(invalidate->addr, invalidate->size);
                    }
                } else {
                    ASSERT(false);
                }
                split.Defer(
                    [state_ptr = &state, fence = next.fence, block = next.block] {
                        SignalCommand(*state_ptr, fence, block);
                    },
                    VideoCommon::GpuSplit::Effect::None,
                    VideoCommon::GpuSplit::FastDrawNeutral);
                split.Publish();
                continue;
            }
            if (auto* submit_list = std::get_if<SubmitListCommand>(&next.data)) {
                Profile::Scope scope{Profile::Zone::Push};
                VideoCommon::Nx2Hazard::SetListEpoch(submit_list->epoch);
                const u64 timeline_seq = submit_list->timeline_seq;
                scheduler.Push(system.GPU(), submit_list->channel, std::move(submit_list->entries));
                VideoCommon::Nx2Timeline::OnFront(timeline_seq);
                VideoCommon::Nx2Timeline::OnBack(timeline_seq);
            } else if (std::holds_alternative<GPUTickCommand>(next.data)) {
                Profile::Scope scope{Profile::Zone::Tick};
                system.GPU().TickWork();
            } else if (auto* run = std::get_if<RunCommand>(&next.data)) {
                Profile::Scope scope{Profile::Zone::Run};
                run->func();
            } else if (const auto* flush = std::get_if<FlushRegionCommand>(&next.data)) {
                Profile::Scope scope{Profile::Zone::FlushInvalidate};
                renderer.ReadRasterizer()->FlushRegion(flush->addr, flush->size);
            } else if (const auto* invalidate = std::get_if<InvalidateRegionCommand>(&next.data)) {
                Profile::Scope scope{Profile::Zone::FlushInvalidate};
                renderer.ReadRasterizer()->OnCacheInvalidation(invalidate->addr, invalidate->size);
            } else {
                ASSERT(false);
            }
            SignalCommand(state, next.fence, next.block);
        }
    });
}

void ThreadManager::SubmitList(s32 channel, Tegra::CommandList&& entries, bool is_async) {
    PushCommand(SubmitListCommand(channel, std::move(entries)), false, is_async);
}

void ThreadManager::FlushRegion(DAddr addr, u64 size, bool is_async) {
    if (!is_async) {
        PushCommand(FlushRegionCommand(addr, size), false, is_async);
    }
}

void ThreadManager::TickGPU(bool is_async) {
    PushCommand(GPUTickCommand(), false, is_async);
}

void ThreadManager::Run(std::function<void()>&& func, bool is_async, bool before_later_reads) {
    PushCommand(RunCommand{std::move(func), before_later_reads}, false, is_async);
}

void ThreadManager::InvalidateRegion(DAddr addr, u64 size) {
    rasterizer->OnCacheInvalidation(addr, size);
}

void ThreadManager::FlushAndInvalidateRegion(DAddr addr, u64 size, bool is_async) {
    if (Settings::IsGPULevelHigh()) {
        if (!is_async) {
            PushCommand(FlushRegionCommand(addr, size), false, is_async);
        } else {
            auto& gpu = system.GPU();
            const u64 fence = gpu.RequestFlush(addr, size);
            TickGPU(is_async);
            if (!gpu.WaitForSyncOperation(fence)) {
                return;
            }
        }
    }
    rasterizer->OnCacheInvalidation(addr, size);
}

u64 ThreadManager::PushCommand(CommandData&& command_data, bool block, bool is_async) {
    if (!is_async) {
        block = true;
    }

    if (Core::Det::GpuGateArmed() && Core::Det::OnCpuThread()) {
        while (state.queue.Full() && Core::Det::GpuWindow(system, "queue-full")) {
        }
    }

    std::unique_lock lk(state.write_lock);
    const u64 fence{++state.last_fence};
    if (Core::Det::g_mode_requested) {
        Core::Det::GpuNotePush();
    }
    state.queue.EmplaceWait(std::move(command_data), fence, block);
    if (Tegra::Nx2PendingWake::On()) [[unlikely]] {
        Tegra::Nx2PendingWake::Wake(Tegra::Nx2PendingWake::push_seq, Tegra::Nx2PendingWake::ByPush);
    }

    if (block) {
        if (Core::Det::GpuGateArmed() && Core::Det::OnCpuThread()) {
            lk.unlock();
            Core::Det::GpuWindow(system, "blocking-command");
            lk.lock();
        }
        state.cv.wait(lk, thread.get_stop_token(), [this, fence] {
            return fence <= state.signaled_fence.load(std::memory_order_relaxed);
        });
    }

    return fence;
}

void ThreadManager::RequestStop() {
    thread.request_stop();
}

void ThreadManager::NotifyShutdown() {
    if (thread.joinable()) {
        thread.request_stop();
        thread.join();
    }
    Core::Det::GpuThreadStopped();
    VideoCommon::GpuSplit::Get().Stop();
}

}
