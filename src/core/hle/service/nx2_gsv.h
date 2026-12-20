// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <filesystem>
#include <algorithm>
#include <array>
#include <functional>
#include <bit>
#include <thread>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <set>
#include <span>
#include <string>
#include <cstdlib>
#include <cstdio>
#include <initializer_list>
#include <limits>
#include <atomic>
#include <deque>
#include <map>
#include <optional>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include "common/alignment.h"
#include "common/div_ceil.h"
#include "common/frame_capture_list.h"
#include "common/game_ids.h"
#include "common/game_presets.h"
#include "common/nx2_sampler.h"
#include "common/settings.h"
#include "common/thread.h"
#include "core/core.h"
#include "core/device_memory.h"
#include "video_core/nx2_diag.h"
#include "video_core/nx2_spikes.h"
#include "video_core/rasterizer_interface.h"
#include "video_core/renderer_base.h"
#include "core/frontend/framebuffer_layout.h"
#include "core/perf_stats.h"
#include "video_core/gpu.h"
#include "video_core/framebuffer_config.h"
#include "core/core_timing.h"
#include "core/debugger/det_log.h"
#include "core/det_mode.h"
#include "core/hle/kernel/k_client_session.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/kernel/kernel.h"
#include "core/hle/kernel/k_system_resource.h"
#include "core/hle/kernel/k_memory_manager.h"
#include "core/hle/kernel/k_page_group.h"
#include "core/hle/kernel/k_resource_limit.h"
#include "core/hle/kernel/k_server_session.h"
#include "core/hle/kernel/k_event.h"
#include "core/hle/kernel/k_hardware_timer.h"
#include "core/hle/kernel/k_readable_event.h"
#include "core/hle/kernel/k_session.h"
#include "core/hle/kernel/k_thread.h"
#include "core/hle/kernel/k_transfer_memory.h"
#include "core/hle/kernel/svc_results.h"
#include "core/hle/nvn/hle_running.h"
#include "core/hle/nvn/hle_runtime.h"
#include "core/memory.h"
#include "video_core/host1x/host1x.h"
#include "video_core/host1x/nx2_video_decoder.h"
#include "video_core/native_qmd.h"
#include "video_core/nx2.h"
#include "video_core/nx2_job_stats.h"
#include "video_core/nx2_gpu_latency.h"
#include "video_core/nx2_hazard.h"
#include "video_core/nx2_timeline.h"
#include "video_core/nx2_knobs.h"
#include "video_core/textures/decoders.h"
#include "core/hle/service/hle_ipc.h"
#include "core/hle/service/nx2_present.h"
#include "core/hle/service/ipc_helpers.h"
#include "core/hle/service/kernel_helpers.h"
#include "core/hle/service/nx2_video_ready.h"
#include "core/hle/service/nvdrv/core/container.h"
#include "core/hle/service/nvdrv/core/syncpoint_manager.h"
#include "core/hle/service/nvdrv/devices/nx2_stub_device.h"
#include "core/hle/service/nvdrv/nvdrv.h"
#include "core/hle/service/nvdrv/nvdrv_interface.h"
#include "core/hle/service/nx2_stub_interface.h"
#include "core/hle/service/nx2_movie_pacing.h"
#include "core/hle/service/nx2_video_input_queue.h"
#include "core/hle/service/nx2_native_image_directory.h"
#include "core/hle/service/nx2_native_pool.h"
#include "core/hle/service/nx2_frame_interval_driver.h"
#include "core/hle/service/nx2_oot_time.h"
#include "core/hle/service/sm/sm.h"
#include "core/hle/service/server_manager.h"
#include "core/hle/service/service.h"
#include "core/savestate/service_state_blobs.h"

namespace Service {

inline std::chrono::steady_clock::time_point MkwMovieNow(Core::System& system) {
    if (Core::Det::ModeActive()) {
        return std::chrono::steady_clock::time_point{
            std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                system.CoreTiming().GetGlobalTimeNs())};
    }
    return std::chrono::steady_clock::now();
}

template <class T>
inline Kernel::KClientSession* CreateRawSession(Core::System& system, HLERequestContext& ctx,
                                                std::shared_ptr<T> iface) {
    auto& kernel = system.Kernel();
    ASSERT(Kernel::GetCurrentProcess(kernel).GetResourceLimit()->Reserve(
        kernel, Kernel::LimitableResource::SessionCountMax, 1));

    auto* session = Kernel::KSession::Create(kernel);
    session->Initialize(kernel, nullptr, 0);
    Kernel::KSession::Register(kernel, session);

    auto manager =
        std::make_shared<SessionRequestManager>(kernel, ctx.GetManager()->GetServerManager());
    manager->SetSessionHandler(std::move(iface));
    ctx.GetManager()->GetServerManager().RegisterSession(&session->GetServerSession(), manager);
    return &session->GetClientSession();
}

inline void TipcReplyWords(HLERequestContext& ctx, std::span<const u32> words) {
    IPC::ResponseBuilder rb{ctx, static_cast<u32>(2 + words.size())};
    rb.PushRaw<u32>(ResultSuccess.raw);
    for (const u32 w : words) {
        rb.Push<u32>(w);
    }
}

inline void TipcReplyWords(HLERequestContext& ctx, std::initializer_list<u32> words) {
    TipcReplyWords(ctx, std::span<const u32>{words.begin(), words.size()});
}

inline void TipcHandshake(HLERequestContext& ctx, std::string_view session) {
    const auto* w = ctx.CommandBuffer();
    LOG_INFO(Service, "{} TIPC 0 handshake {:#x}", session, u64{w[2]} | (u64{w[3]} << 32));
    TipcReplyWords(ctx, {w[2], w[3]});
}

template <class T>
inline void ReturnRawSession(Core::System& system, HLERequestContext& ctx, std::shared_ptr<T> iface) {
    auto* client = CreateRawSession(system, ctx, std::move(iface));
    IPC::ResponseBuilder rb{ctx, 2, 1, 0};
    rb.Push(ResultSuccess);
    rb.PushCopyObjects(ctx, *client);
}

class INx2NvsrvSession final : public ServiceFramework<INx2NvsrvSession> {
public:
    explicit INx2NvsrvSession(Core::System& system_) : ServiceFramework{system_, "nx2:nvsrv"} {}
};

class INx2SyncptSession final : public ServiceFramework<INx2SyncptSession> {
public:
    explicit INx2SyncptSession(Core::System& system_)
        : ServiceFramework{system_, "nx2:syncpt"}, m_context{system_, "nx2:syncpt"} {
        RegisterHandlersTipc({
            {0, &INx2SyncptSession::Handshake, "Ping"},
            {1, &INx2SyncptSession::GetCount, "GetCount (guessed)"},
            {22, &INx2SyncptSession::GetSlotEvent, "GetSlotEvent (guessed)"},
            {103, &INx2SyncptSession::QueryCounter, "QueryCounter"},
            {201, &INx2SyncptSession::RequestSlotEvent, "RequestSlotEvent (guessed)"},
            {202, &INx2SyncptSession::CancelSlotEvent, "CancelSlotEvent (guessed)"},
            {21, &INx2SyncptSession::StubReplyZeroed, "Unknown21"},
        });
    }

    ~INx2SyncptSession() override {
        {
            std::scoped_lock lk{m_shared->mutex};
            m_shared->alive = false;
        }
        for (auto& [slot, request] : m_requests) {
            Cancel(request);
        }
        for (auto& [slot, event] : m_events) {
            m_context.CloseEvent(event);
        }
    }

private:
    void Handshake(HLERequestContext& ctx) {
        TipcHandshake(ctx, "nx2:syncpt");
    }

    void GetCount(HLERequestContext& ctx) {
        LOG_WARNING(Service, "(STUBBED) nx2:syncpt TIPC 1, returning 32");
        TipcReplyWords(ctx, {32});
    }

    void QueryCounter(HLERequestContext& ctx) {
        const u32 syncpoint = ~ctx.CommandBuffer()[2];
        const u64 value = syncpoint < HostSyncpoints
                              ? system.Host1x().GetSyncpointManager().GetGuestSyncpointValue(syncpoint)
                              : 0;
        LOG_DEBUG(Service, "nx2:syncpt 103 syncpoint={} value={:#x}", syncpoint, value);
        TipcReplyWords(ctx, {static_cast<u32>(value), static_cast<u32>(value >> 32), 0});
    }

    void GetSlotEvent(HLERequestContext& ctx) {
        const u32 slot = ctx.CommandBuffer()[2];
        LOG_WARNING(Service, "(STUBBED) nx2:syncpt TIPC 22 slot={:#x}, returning an event", slot);
        auto*& event = m_events[slot];
        if (event == nullptr) {
            event = m_context.CreateEvent(fmt::format("nx2:syncpt:Slot{:x}", slot));
        }
        IPC::ResponseBuilder rb{ctx, 2, 1, 0};
        rb.Push(ResultSuccess);
        rb.PushCopyObjects(ctx, event->GetReadableEvent());
    }

    struct SlotRequest {
        u32 syncpoint{};
        u64 value{};
        std::atomic<bool> pending{};
        Tegra::Host1x::SyncpointManager::ActionHandle handle{};
    };

    struct SharedState {
        std::mutex mutex;
        bool alive{true};
    };

    void RequestSlotEvent(HLERequestContext& ctx) {
        const auto* cmd_buf = ctx.CommandBuffer();
        const u32 slot = cmd_buf[2];
        const u32 syncpoint = ~cmd_buf[3];
        const u64 value = u64{cmd_buf[4]} | (u64{cmd_buf[5]} << 32);
        const u32 mode = cmd_buf[6];
        LOG_DEBUG(Service, "nx2:syncpt TIPC 201 slot={:#x} syncpoint={} value={:#x} mode={}", slot,
                  syncpoint, value, mode);
        auto*& event = m_events[slot];
        if (event == nullptr) {
            event = m_context.CreateEvent(fmt::format("nx2:syncpt:Slot{:x}", slot));
        }
        if (syncpoint >= HostSyncpoints) {
            LOG_WARNING(Service, "nx2:syncpt TIPC 201 syncpoint {} out of range, signalling",
                        syncpoint);
            event->Signal(system.Kernel());
            TipcReplyWords(ctx, {});
            return;
        }
        auto& request = m_requests[slot];
        Cancel(request);
        event->Clear(system.Kernel());
        request.syncpoint = syncpoint;
        request.value = value;
        Register(slot, request, event);
        TipcReplyWords(ctx, {});
    }

    void Register(u32 slot, SlotRequest& request, Kernel::KEvent* event) {
        (void)slot;
        request.pending = true;
        auto& manager = system.Host1x().GetSyncpointManager();
        request.handle = manager.RegisterGuestAction(
            request.syncpoint, static_cast<u32>(request.value),
            [shared = m_shared, &kernel = system.Kernel(), &request, event] {
                std::scoped_lock lk{shared->mutex};
                if (!shared->alive) {
                    return;
                }
                request.pending = false;
                event->Signal(kernel);
            });
    }

public:
    bool CaptureSaveState(SaveStateBlob& out) override {
        Core::SaveState::ServiceBlobs::Nx2SyncptState state{};
        for (const auto& [slot, request] : m_requests) {
            if (request.pending.load()) {
                state.pending.push_back({slot, request.syncpoint, request.value});
            }
        }
        auto ar = Common::SaveState::Archive::ForWrite();
        if (!state.Serialize(ar)) {
            return false;
        }
        out.kind = Core::SaveState::ServiceBlobs::KindNx2Syncpt;
        out.data = ar.TakeBuffer();
        return true;
    }

    SameBootPolicy SaveStateSameBootPolicy() const override {
        return SameBootPolicy::Restore;
    }
    bool RestoreSaveStateSameBoot(const SaveStateBlob& blob) override {
        Core::SaveState::ServiceBlobs::Nx2SyncptState state{};
        if (!ParseSyncptBlob(blob, state)) {
            return false;
        }
        for (auto& [slot, request] : m_requests) {
            Cancel(request);
        }
        return ApplySyncptState(state);
    }

    bool RestoreSaveState(const SaveStateBlob& blob) override {
        Core::SaveState::ServiceBlobs::Nx2SyncptState state{};
        if (!ParseSyncptBlob(blob, state)) {
            return false;
        }
        return ApplySyncptState(state);
    }

    static bool ParseSyncptBlob(const SaveStateBlob& blob,
                                Core::SaveState::ServiceBlobs::Nx2SyncptState& state) {
        if (blob.kind != Core::SaveState::ServiceBlobs::KindNx2Syncpt) {
            return false;
        }
        auto ar = Common::SaveState::Archive::ForRead(blob.data);
        if (!state.Serialize(ar) || ar.Remaining() != 0) {
            return false;
        }
        std::set<u32> slots;
        for (const auto& saved : state.pending) {
            if (saved.syncpoint >= HostSyncpoints || !slots.insert(saved.slot).second) {
                return false;
            }
        }
        return true;
    }

    bool ApplySyncptState(const Core::SaveState::ServiceBlobs::Nx2SyncptState& state) {
        for (const auto& saved : state.pending) {
            auto*& event = m_events[saved.slot];
            if (event == nullptr) {
                event = m_context.CreateEvent(fmt::format("nx2:syncpt:Slot{:x}", saved.slot));
            }
            auto& request = m_requests[saved.slot];
            Cancel(request);
            request.syncpoint = saved.syncpoint;
            request.value = saved.value;
            Register(saved.slot, request, event);
        }
        LOG_INFO(Service, "nx2:syncpt save state: {} pending slot requests", state.pending.size());
        return true;
    }

private:

    void CancelSlotEvent(HLERequestContext& ctx) {
        const u32 slot = ctx.CommandBuffer()[2];
        LOG_DEBUG(Service, "nx2:syncpt TIPC 202 slot={:#x}", slot);
        if (auto it = m_requests.find(slot); it != m_requests.end()) {
            Cancel(it->second);
        }
        auto*& event = m_events[slot];
        if (event == nullptr) {
            event = m_context.CreateEvent(fmt::format("nx2:syncpt:Slot{:x}", slot));
        }
        event->Signal(system.Kernel());
        TipcReplyWords(ctx, {});
    }

    bool Cancel(SlotRequest& request) {
        if (request.pending.exchange(false)) {
            system.Host1x().GetSyncpointManager().DeregisterGuestAction(request.syncpoint,
                                                                        request.handle);
            return true;
        }
        return false;
    }

    static constexpr u32 HostSyncpoints = 192;

    KernelHelpers::ServiceContext m_context;
    std::map<u32, Kernel::KEvent*> m_events;
    std::map<u32, SlotRequest> m_requests;
    std::shared_ptr<SharedState> m_shared = std::make_shared<SharedState>();
};

class INx2GpuSession final : public ServiceFramework<INx2GpuSession> {
public:
    explicit INx2GpuSession(Core::System& system_)
        : ServiceFramework{system_, "nx2:gpu"}, m_context{system_, "nx2:gpu"} {
        RegisterHandlersTipc({
            {0, &INx2GpuSession::Handshake, "Handshake"},
            {11, &INx2GpuSession::GetIdRange, "GetEventIdRange"},
            {12, &INx2GpuSession::GetIdEvent, "CreateEvent"},
            {21, &INx2GpuSession::Start, "RequestKUserWorkerSession"},
            {22, &INx2GpuSession::OpenSubSession, "GetKUserWorkerSession"},
            {33, &INx2GpuSession::GetCount33, "CreateGpuAddressSpace"},
            {41, &INx2GpuSession::CreateGraphicsDevice, "CreateGraphicsDevice"},
            {42, &INx2GpuSession::DestroyGraphicsDevice, "DestroyGraphicsDevice"},
            {201, &INx2GpuSession::GetUserPartition, "GetUserPartitionGpuAddress"},
            {202, &INx2GpuSession::GetGsvPartition, "GetGsvPartitionGpuAddress"},
            {203, &INx2GpuSession::GetVaRange, "GetVaRange (guessed)"},
            {101, &INx2GpuSession::SubRegisterMemory, "CreateGpuMemory"},
            {102, &INx2GpuSession::SubDestroyMemory, "DestroyGpuMemory"},
            {211, &INx2GpuSession::SubSubmitJob, "NormalMapGpuMemory4K"},
            {212, &INx2GpuSession::SubModifyKind, "NormalModifyMemoryKind4K"},
            {213, &INx2GpuSession::SubUnmapJob, "NormalUnmapGpuMemory4K"},
            {214, &INx2GpuSession::SubCreateGpuOnlyRegion, "CreateSparseRegion"},
            {215, &INx2GpuSession::SubDestroySparseRegion, "DestroySparseRegion"},
            {216, &INx2GpuSession::SubSparseMap, "ExecuteSparseMapRequests"},
            {23, &INx2GpuSession::StubReplyZeroed, "Unknown23"},
            {24, &INx2GpuSession::StubReplyZeroed, "Unknown24"},
            {25, &INx2GpuSession::StubReplyZeroed, "Unknown25"},
            {34, &INx2GpuSession::StubReplyZeroed, "Unknown34"},
            {51, &INx2GpuSession::StubReplyZeroed, "Unknown51"},
            {8001, &INx2GpuSession::StubReplyZeroed, "Unknown8001"},
            {8002, &INx2GpuSession::StubReplyZeroed, "Unknown8002"},
            {8003, &INx2GpuSession::StubReplyZeroed, "Unknown8003"},
            {8004, &INx2GpuSession::StubReplyZeroed, "Unknown8004"},
        });
        if (LazySparseRegions()) {
            Tegra::Nx2SetSparseBacking(
                [this](u64 gpu_address, u64 size, const u8* data) {
                    BackSparseWrite(gpu_address, size, data);
                });
        }
    }

    ~INx2GpuSession() override {
        Tegra::Nx2SetSparseBacking({});
        for (auto* event : m_events) {
            if (event != nullptr) {
                m_context.CloseEvent(event);
            }
        }
    }

    bool CaptureSaveState(SaveStateBlob& out) override {
        using State = Core::SaveState::ServiceBlobs::Nx2GpuState;
        std::scoped_lock lk{m_region_mutex};
        FreeReleasedRegions();
        if (!m_gpu_only_regions.empty() || !m_released_regions.empty()) {
            out.refusal = fmt::format("{} GPU-only/sparse backings ({} MiB, {} being released) "
                                      "hold GPU-written data that is not saved yet",
                                      m_gpu_only_regions.size(), m_gpu_only_bytes >> 20,
                                      m_released_regions.size());
            return false;
        }
        State state{};
        state.next_memory_handle = m_next_memory_handle;
        for (u32 id = 0; id < m_devices.size(); ++id) {
            if (m_devices[id]) {
                state.devices |= u64{1} << id;
            }
        }
        for (const auto& [handle, memory] : m_memory) {
            state.memory.push_back({handle, 0, memory.address, memory.size});
        }
        for (const auto& [start, region] : m_sparse_regions) {
            for (const u8 block : region.blocks) {
                if (block == BlockPending || block == BlockBacked) {
                    out.refusal = fmt::format("sparse region at {:#x} has a block being backed",
                                              start);
                    return false;
                }
            }
            state.regions.push_back({start, region.size, u8{region.gpu_only}, u8{region.tiles},
                                     u8{region.warned}, {}});
            state.region_blocks.insert(state.region_blocks.end(), region.blocks.begin(),
                                       region.blocks.end());
            if (region.tiles) {
                State::PackBits(state.region_tile_pages, region.tile_pages);
            }
        }
        for (const auto& [address, size] : m_gpu_only_ranges) {
            state.gpu_only_ranges.push_back({address, size});
        }
        for (const auto& [address, tile] : m_gpu_only_tiles) {
            state.gpu_only_tiles.push_back(
                {address, tile.size, tile.region, tile.offset, tile.memory_handle, 0});
        }
        for (const auto& [key, value] : m_gpu_only_memory) {
            state.gpu_only_memory.push_back({key.second, value.first, value.second, key.first, 0});
        }
        for (const auto& [key, region] : m_shared_memory) {
            state.shared_memory.push_back({key.second, region, key.first, 0});
        }
        state.shared_regions.assign(m_shared_regions.begin(), m_shared_regions.end());
        state.gpu_only_tile_max = m_gpu_only_tile_max;
        state.gpu_only_tile_bytes = m_gpu_only_tile_bytes;
        state.tile_bytes = m_tile_bytes;
        state.alias_hint = m_alias_hint.load();
        const auto video = Tegra::Nx2SnapshotSparse();
        state.sparse_low = video.low;
        state.sparse_high = video.high;
        for (const auto& [start, region] : video.regions) {
            state.video_regions.push_back(
                {start, region.size, region.block_size, region.written.size(), region.mapped.size()});
            State::PackBits(state.video_bits, region.written);
            State::PackBits(state.video_bits, region.mapped);
        }
        Tegra::Nx2SnapshotSemaphores(state.semaphore_regions, state.semaphore_direct);
        const auto qmds = Tegra::NativeQmdScheduler::SnapshotStates();
        state.qmd_states.reserve(qmds.size());
        for (const auto& q : qmds) {
            state.qmd_states.push_back({q.address, q.descriptor, q.dependencies, q.deferred,
                                        q.loaded, q.scheduled, q.completed, {}});
        }
        LOG_INFO(Service, "nx2:gpu save state: {} native QMDs in the dependency table, {} waiting",
                 qmds.size(), Tegra::NativeQmdScheduler::PendingStates(qmds));
        auto ar = Common::SaveState::Archive::ForWrite();
        if (!state.Serialize(ar)) {
            return false;
        }
        LOG_INFO(Service, "nx2:gpu save state: {} memory handles, {} lazily backed regions, {} "
                          "GPU-only ranges, {} GPU-only tiles, {} MiB of sparse tiles mapped",
                 state.memory.size(), state.regions.size(), state.gpu_only_ranges.size(),
                 state.gpu_only_tiles.size(), m_tile_bytes >> 20);
        out.kind = Core::SaveState::ServiceBlobs::KindNx2Gpu;
        out.data = ar.TakeBuffer();
        return true;
    }

    bool RestoreSaveState(const SaveStateBlob& blob) override {
        using State = Core::SaveState::ServiceBlobs::Nx2GpuState;
        if (blob.kind != Core::SaveState::ServiceBlobs::KindNx2Gpu || !m_memory.empty() ||
            m_next_memory_handle != 1) {
            return false;
        }
        static_assert(SparseBlockSize == State::RegionBlockSize);
        static_assert(BlockEmpty == State::RegionBlockEmpty &&
                      BlockFailed == State::RegionBlockFailed &&
                      BlockWritten == State::RegionBlockWritten);
        State state{};
        auto ar = Common::SaveState::Archive::ForRead(blob.data);
        if (!state.Serialize(ar) || ar.Remaining() != 0) {
            return false;
        }
        std::string why;
        if (!state.CheckLayout(SaveStateLimits(), why)) {
            LOG_ERROR(Service, "nx2:gpu save state: {}", why);
            return false;
        }
        std::scoped_lock lk{m_region_mutex};
        if (!m_sparse_regions.empty() || !m_gpu_only_ranges.empty() ||
            !m_gpu_only_regions.empty()) {
            LOG_ERROR(Service, "nx2:gpu save state: this boot already has GPU regions");
            return false;
        }
        std::map<u64, SparseRegion> regions;
        size_t block_pos = 0;
        size_t page_pos = 0;
        for (const auto& r : state.regions) {
            const u64 blocks = Common::DivCeil(r.size, SparseBlockSize);
            if (r.size == 0 || blocks > state.region_blocks.size() - block_pos) {
                LOG_ERROR(Service, "nx2:gpu save state: region {:#x} block data is short", r.start);
                return false;
            }
            SparseRegion region{
                .gpu_only = r.gpu_only != 0,
                .size = r.size,
                .blocks = std::vector<u8>(state.region_blocks.begin() + block_pos,
                                          state.region_blocks.begin() + block_pos + blocks),
                .warned = r.warned != 0,
                .tiles = r.tiles != 0,
            };
            block_pos += blocks;
            for (const u8 block : region.blocks) {
                if (block != BlockEmpty && block != BlockFailed && block != BlockWritten) {
                    LOG_ERROR(Service, "nx2:gpu save state: region {:#x} has a backed block",
                              r.start);
                    return false;
                }
            }
            if (region.tiles &&
                !State::UnpackBits(state.region_tile_pages, page_pos,
                                   Common::DivCeil(r.size, Core::Memory::YUZU_PAGESIZE),
                                   region.tile_pages)) {
                LOG_ERROR(Service, "nx2:gpu save state: region {:#x} tile data is short", r.start);
                return false;
            }
            regions.emplace(r.start, std::move(region));
        }
        Tegra::Nx2SparseSnapshot video{state.sparse_low, state.sparse_high, {}};
        size_t bit_pos = 0;
        for (const auto& v : state.video_regions) {
            Tegra::Nx2SparseRegionState region{v.size, v.block_size, {}, {}};
            if (!State::UnpackBits(state.video_bits, bit_pos, v.written_count, region.written) ||
                !State::UnpackBits(state.video_bits, bit_pos, v.mapped_count, region.mapped)) {
                LOG_ERROR(Service, "nx2:gpu save state: video_core region {:#x} data is short",
                          v.start);
                return false;
            }
            video.regions.emplace(v.start, std::move(region));
        }
        if (block_pos != state.region_blocks.size() || page_pos != state.region_tile_pages.size() ||
            bit_pos != state.video_bits.size()) {
            LOG_ERROR(Service, "nx2:gpu save state: region data has trailing bytes");
            return false;
        }
        const bool exact_semaphores = state.version >= 3;

        m_next_memory_handle = state.next_memory_handle;
        for (u32 id = 0; id < m_devices.size(); ++id) {
            m_devices[id] = ((state.devices >> id) & 1) != 0;
        }
        u32 semaphores = 0;
        for (const auto& memory : state.memory) {
            m_memory[memory.handle] = {memory.address, memory.size};
            if (memory.size == 0x2000) {
                if (!exact_semaphores) {
                    Tegra::Nx2AddSemaphoreRegion(memory.address);
                }
                ++semaphores;
            }
        }
        if (exact_semaphores) {
            std::vector<Tegra::NativeQmdScheduler::SavedState> qmds;
            qmds.reserve(state.qmd_states.size());
            for (const auto& q : state.qmd_states) {
                qmds.push_back({q.address, q.descriptor, q.dependencies, q.deferred, q.loaded,
                                q.scheduled, q.completed, {}});
            }
            Tegra::NativeQmdScheduler::RestoreStates(qmds);
            LOG_INFO(Service, "nx2:gpu save state: {} native QMDs restored, {} waiting",
                     qmds.size(), Tegra::NativeQmdScheduler::PendingStates(qmds));
            Tegra::Nx2RestoreSemaphores(state.semaphore_regions, state.semaphore_direct);
            const auto used = std::count_if(state.semaphore_regions.begin(),
                                            state.semaphore_regions.end(),
                                            [](u64 start) { return start != 0; });
            LOG_INFO(Service, "nx2:gpu save state: semaphore mirror table restored, {} of {} "
                              "slots in use",
                     used, state.semaphore_regions.size());
        }
        m_sparse_regions = std::move(regions);
        for (const auto& r : state.gpu_only_ranges) {
            m_gpu_only_ranges[r.address] = r.size;
        }
        for (const auto& t : state.gpu_only_tiles) {
            m_gpu_only_tiles[t.address] = {t.size, t.region, t.memory_handle, t.offset};
        }
        for (const auto& m : state.gpu_only_memory) {
            m_gpu_only_memory[{m.handle, m.offset}] = {m.end, m.region};
        }
        for (const auto& m : state.shared_memory) {
            m_shared_memory[{m.handle, m.offset}] = m.region;
        }
        m_shared_regions.insert(state.shared_regions.begin(), state.shared_regions.end());
        m_gpu_only_tile_max = state.gpu_only_tile_max;
        m_gpu_only_tile_bytes = state.gpu_only_tile_bytes;
        m_tile_bytes = state.tile_bytes;
        m_alias_hint.store(state.alias_hint);
        Tegra::Nx2RestoreSparse(std::move(video));
        LOG_INFO(Service, "nx2:gpu save state: {} memory handles ({} semaphore regions), next {}; "
                          "{} lazily backed regions, {} GPU-only ranges, {} GPU-only tiles, {} MiB "
                          "of sparse tiles mapped",
                 m_memory.size(), semaphores, m_next_memory_handle, m_sparse_regions.size(),
                 m_gpu_only_ranges.size(), m_gpu_only_tiles.size(), m_tile_bytes >> 20);
        return true;
    }

    SameBootPolicy SaveStateSameBootPolicy() const override {
        return SameBootPolicy::Restore;
    }

    bool CanRestoreSaveStateSameBoot(const SaveStateBlob& blob, std::string& why) override {
        return MatchSameBootLayout(blob, why).has_value();
    }

    bool RestoreSaveStateSameBoot(const SaveStateBlob& blob) override {
        std::string why;
        const auto saved = MatchSameBootLayout(blob, why);
        if (!saved) {
            LOG_ERROR(Service, "nx2:gpu same-boot load: {}", why);
            return false;
        }
        std::vector<Tegra::NativeQmdScheduler::SavedState> qmds;
        qmds.reserve(saved->qmd_states.size());
        for (const auto& q : saved->qmd_states) {
            qmds.push_back({q.address, q.descriptor, q.dependencies, q.deferred, q.loaded,
                            q.scheduled, q.completed, {}});
        }
        Tegra::NativeQmdScheduler::RestoreStates(qmds);
        if (!Tegra::Nx2RestoreSemaphores(saved->semaphore_regions, saved->semaphore_direct)) {
            LOG_ERROR(Service, "nx2:gpu same-boot load: semaphore mirror table doesn't fit");
            return false;
        }
        m_alias_hint.store(saved->alias_hint);
        LOG_INFO(Service, "nx2:gpu same-boot load: {} native QMDs and the semaphore mirror table "
                          "restored",
                 qmds.size());
        return true;
    }

    static Core::SaveState::ServiceBlobs::Nx2GpuState::Limits SaveStateLimits() {
        return {Core::Memory::YUZU_PAGESIZE, Tegra::Nx2SparseTileSize,
                Tegra::Nx2MaxSemaphoreRegions, Tegra::Nx2MaxSemaphoreRegions * (0x1000 / 4 / 64)};
    }

private:
    std::optional<Core::SaveState::ServiceBlobs::Nx2GpuState> MatchSameBootLayout(
        const SaveStateBlob& blob, std::string& why) {
        using State = Core::SaveState::ServiceBlobs::Nx2GpuState;
        if (blob.kind != Core::SaveState::ServiceBlobs::KindNx2Gpu) {
            why = "the saved nx2:gpu state has the wrong kind";
            return std::nullopt;
        }
        State saved{};
        auto saved_ar = Common::SaveState::Archive::ForRead(blob.data);
        if (!saved.Serialize(saved_ar) || saved_ar.Remaining() != 0) {
            why = "the saved nx2:gpu state is damaged";
            return std::nullopt;
        }
        if (saved.version != State::Version) {
            why = fmt::format("the saved nx2:gpu state is version {}, same-boot loads need {}",
                              saved.version, State::Version);
            return std::nullopt;
        }
        if (!saved.CheckLayout(SaveStateLimits(), why)) {
            return std::nullopt;
        }
        SaveStateBlob live_blob{};
        if (!CaptureSaveState(live_blob)) {
            why = fmt::format("the live nx2:gpu state can't be captured: {}", live_blob.refusal);
            return std::nullopt;
        }
        State live{};
        auto live_ar = Common::SaveState::Archive::ForRead(live_blob.data);
        if (!live.Serialize(live_ar)) {
            why = "the live nx2:gpu state can't be read back";
            return std::nullopt;
        }
        const auto layout = [](State state) {
            state.qmd_states.clear();
            state.semaphore_regions.clear();
            state.semaphore_direct.clear();
            state.alias_hint = 0;
            auto ar = Common::SaveState::Archive::ForWrite();
            state.Serialize(ar);
            return ar.TakeBuffer();
        };
        if (layout(saved) != layout(live)) {
            why = "GPU memory handles, sparse regions or GPU-only ranges changed since the save";
            return std::nullopt;
        }
        return saved;
    }

    void Handshake(HLERequestContext& ctx) {
        TipcHandshake(ctx, "nx2:gpu");
    }

    static constexpr u32 NumIds = 32;

    Kernel::KEvent* EventFor(u32 id) {
        id %= NumIds;
        if (m_events[id] == nullptr) {
            m_events[id] = m_context.CreateEvent(fmt::format("nx2:gpu:Event{}", id));
        }
        return m_events[id];
    }

    void GetIdRange(HLERequestContext& ctx) {
        LOG_WARNING(Service, "(STUBBED) nx2:gpu TIPC 11, returning [0, {}]", NumIds - 1);
        TipcReplyWords(ctx, {0, NumIds - 1});
    }

    void GetIdEvent(HLERequestContext& ctx) {
        const u32 id = ctx.CommandBuffer()[2];
        LOG_WARNING(Service, "(STUBBED) nx2:gpu TIPC 12 id={}", id);
        IPC::ResponseBuilder rb{ctx, 2, 1, 0};
        rb.Push(ResultSuccess);
        rb.PushCopyObjects(ctx, EventFor(id)->GetReadableEvent());
    }

    void Start(HLERequestContext& ctx) {
        const u32 id = ctx.CommandBuffer()[2];
        LOG_WARNING(Service, "(STUBBED) nx2:gpu TIPC 21 id={}, signalling completion", id);
        EventFor(id)->Signal(system.Kernel());
        IPC::ResponseBuilder rb{ctx, 2};
        rb.Push(ResultSuccess);
    }

    void GetCount33(HLERequestContext& ctx) {
        LOG_WARNING(Service, "(STUBBED) nx2:gpu TIPC 33 [2]={:#x}, returning 1", ctx.CommandBuffer()[2]);
        TipcReplyWords(ctx, {1});
    }

    void GetVaRange(HLERequestContext& ctx) {
        LOG_WARNING(Service, "(STUBBED) nx2:gpu TIPC 203 [2]={:#x}", ctx.CommandBuffer()[2]);
        constexpr u64 kind = 1;
        constexpr u64 start = 0x8000000ULL;
        constexpr u64 size = 0xC000000000ULL - start;
        TipcReplyWords(ctx, {static_cast<u32>(kind), static_cast<u32>(kind >> 32),
                             static_cast<u32>(start), static_cast<u32>(start >> 32),
                             static_cast<u32>(size), static_cast<u32>(size >> 32)});
    }

    void GetUserPartition(HLERequestContext& ctx) {
        LOG_WARNING(Service, "(STUBBED) nx2:gpu TIPC 201 [2]={:#x}", ctx.CommandBuffer()[2]);
        constexpr u64 first = 0x8000000ULL;
        constexpr u64 second = 0xC000000000ULL - first;
        TipcReplyWords(ctx, {static_cast<u32>(first), static_cast<u32>(first >> 32),
                             static_cast<u32>(second), static_cast<u32>(second >> 32)});
    }

    void GetGsvPartition(HLERequestContext& ctx) {
        LOG_WARNING(Service, "(STUBBED) nx2:gpu TIPC 202 [2]={:#x}, empty", ctx.CommandBuffer()[2]);
        TipcReplyWords(ctx, {~0U, ~0U, 0, 0});
    }

    void CreateGraphicsDevice(HLERequestContext& ctx) {
        const auto* b = ctx.CommandBuffer();
        const u64 name = u64{b[2]} | (u64{b[3]} << 32);
        const u64 flags = u64{b[4]} | (u64{b[5]} << 32);
        u32 id = 0;
        for (u32 candidate = 1; candidate < m_devices.size(); ++candidate) {
            if (!m_devices[candidate]) {
                m_devices[candidate] = true;
                id = candidate;
                break;
            }
        }
        LOG_INFO(Service, "nx2:gpu 41 create graphics device name={:#x} flags={:#x} -> id {}", name,
                 flags, id);
        IPC::ResponseBuilder rb{ctx, 3};
        rb.Push(id != 0 ? ResultSuccess : Kernel::ResultOutOfResource);
        rb.Push(id);
    }

    void DestroyGraphicsDevice(HLERequestContext& ctx) {
        const u32 id = ctx.CommandBuffer()[2] & 0xff;
        const bool existed = id < m_devices.size() && std::exchange(m_devices[id], false);
        IPC::ResponseBuilder rb{ctx, 2};
        rb.Push(existed ? ResultSuccess : Kernel::ResultNotFound);
    }

    void OpenSubSession(HLERequestContext& ctx) {
        LOG_WARNING(Service, "(STUBBED) nx2:gpu TIPC 22, returning a sub-session on nx2:gpu");
        ReturnRawSession(system, ctx, std::static_pointer_cast<INx2GpuSession>(shared_from_this()));
    }

    void SubRegisterMemory(HLERequestContext& ctx) {
        const VideoCommon::Nx2JobStats::Timer timer{VideoCommon::Nx2JobStats::Kind::Register};
        const auto* b = ctx.CommandBuffer();
        const u64 start = u64{b[2]} | (u64{b[3]} << 32);
        const u64 last = u64{b[4]} | (u64{b[5]} << 32);
        LOG_DEBUG(Service, "nx2:gpu sub 101 start={:#x} last={:#x} [6]={:#x} [7]={:#x}", start,
                    last, b[6], b[7]);
        if (last > start) {
            Nvidia::Devices::Nx2GpuMemoryRegistry::Get().Register(start, last - start + 1);
            if (last - start + 1 == 0x2000) {
                Tegra::Nx2AddSemaphoreRegion(start);
                LOG_DEBUG(Service, "nx2:gpu semaphore page {:#x} mirrored to {:#x}", start + 0x1000,
                         start);
            }
        }
        const u32 handle = m_next_memory_handle++;
        m_memory[handle] = {start, last - start + 1};
        TipcReplyWords(ctx, {handle});
    }

    template <size_t Slot>
    void SubSlotJob(HLERequestContext& ctx) {
        const auto* w = ctx.CommandBuffer();
        LOG_DEBUG(Service, "(STUBBED) nx2:gpu {} words {:08x} slot={}", ctx.GetCommand(),
                 fmt::join(std::span<const u32>{w + 2, 18}, " "), w[Slot]);
        EventFor(w[Slot])->Signal(system.Kernel());
        IPC::ResponseBuilder rb{ctx, 2};
        rb.Push(ResultSuccess);
    }

    void SubSubmitJob(HLERequestContext& ctx) {
        const VideoCommon::Nx2JobStats::Timer timer{VideoCommon::Nx2JobStats::Kind::Map};
        const auto* cmd_buf = ctx.CommandBuffer();
        const u32 slot = cmd_buf[17];
        const u64 a = u64{cmd_buf[3]} | (u64{cmd_buf[4]} << 32);
        const u64 b = u64{cmd_buf[5]} | (u64{cmd_buf[6]} << 32);
        const u64 c = u64{cmd_buf[8]} | (u64{cmd_buf[9]} << 32);
        const u32 handle = cmd_buf[7];
        LOG_DEBUG(Service, "nx2:gpu 211 map [{:#x}, {:#x}] handle={} offset={:#x} slot={}", a, b,
                 handle, c, slot);
        if (const auto it = m_memory.find(handle); it != m_memory.end() && b > a) {
            const u64 cpu = it->second.address + c;
            Nvidia::Devices::Nx2GpuMemoryRegistry::Get().MapAt(a, cpu, b - a + 1);
        } else {
            LOG_WARNING(Service, "nx2:gpu 211 map of unknown handle {}", handle);
        }
        EventFor(slot)->Signal(system.Kernel());
        IPC::ResponseBuilder rb{ctx, 2};
        rb.Push(ResultSuccess);
    }

    void SubModifyKind(HLERequestContext& ctx) {
        const auto* w = ctx.CommandBuffer();
        const u64 first = u64{w[3]} | (u64{w[4]} << 32);
        const u64 last = u64{w[5]} | (u64{w[6]} << 32);
        const u32 kind = w[7] & 0xff;
        LOG_DEBUG(Service, "nx2:gpu 212 modify [{:#x}, {:#x}] kind={:#x} fallback={:#x} slot={}",
                  first, last, kind, w[8] & 0xff, w[10]);
        EventFor(w[10])->Signal(system.Kernel());
        TipcReplyWords(ctx, {kind});
    }

    void SubUnmapJob(HLERequestContext& ctx) {
        const VideoCommon::Nx2JobStats::Timer timer{VideoCommon::Nx2JobStats::Kind::Unmap};
        const auto* w = ctx.CommandBuffer();
        const u64 first = u64{w[3]} | (u64{w[4]} << 32);
        const u64 last = u64{w[5]} | (u64{w[6]} << 32);
        LOG_DEBUG(Service, "nx2:gpu 213 unmap [{:#x}, {:#x}] slot={}", first, last, w[8]);
        if (last > first) {
            Nvidia::Devices::Nx2GpuMemoryRegistry::Get().Unmap(first, last - first + 1);
        }
        SignalAfterGpu(w[8]);
        IPC::ResponseBuilder rb{ctx, 2};
        rb.Push(ResultSuccess);
    }

    void SignalAfterGpu(u32 slot, bool release_memory = false) {
        auto* const event = EventFor(slot);
        system.GPU().RunInOrder([this, event, release_memory] {
            if (release_memory) {
                system.GPU().Renderer().ReadRasterizer()->SignalFence(
                    [this, event] { event->Signal(system.Kernel()); }, true);
            } else {
                event->Signal(system.Kernel());
            }
        });
    }

    void QueueBackingRelease(std::shared_ptr<std::atomic<bool>> done) {
        system.GPU().RunInOrder([this, done] {
            system.GPU().Renderer().ReadRasterizer()->SignalFence(
                [done] { done->store(true, std::memory_order_release); }, true);
        });
    }

    void SubDestroyMemory(HLERequestContext& ctx) {
        const VideoCommon::Nx2JobStats::Timer timer{VideoCommon::Nx2JobStats::Kind::Unmap};
        const auto* w = ctx.CommandBuffer();
        const u32 handle = w[2];
        if (const auto it = m_memory.find(handle); it != m_memory.end()) {
            const auto [address, size] = it->second;
            LOG_DEBUG(Service, "nx2:gpu 102 destroy handle={} [{:#x}, +{:#x}] slot={}", handle,
                      address, size, w[3]);
            if (size != 0) {
                Nvidia::Devices::Nx2GpuMemoryRegistry::Get().Unregister(address, size);
            }
            if (size == 0x2000) {
                Tegra::Nx2RemoveSemaphoreRegion(address);
            }
            m_memory.erase(it);
        } else {
            LOG_WARNING(Service, "nx2:gpu 102 destroy of unknown handle {}", handle);
        }
        SignalAfterGpu(w[3], true);
        IPC::ResponseBuilder rb{ctx, 2};
        rb.Push(ResultSuccess);
    }

    void SubCreateGpuOnlyRegion(HLERequestContext& ctx) {
        const auto* w = ctx.CommandBuffer();
        const u64 start = u64{w[3]} | (u64{w[4]} << 32);
        const u64 last = u64{w[5]} | (u64{w[6]} << 32);
        const u32 slot = w[11];
        LOG_DEBUG(Service, "nx2:gpu 214 words {:#x} {:#x} {:#x} {:#x} {:#x} {:#x} {:#x} {:#x} {:#x} {:#x} {:#x} {:#x}",
                 w[1], w[2], w[3], w[4], w[5], w[6], w[7], w[8], w[9], w[10], w[11], w[12]);
        if (last > start && ((last + 1 - start) % Core::Memory::YUZU_PAGESIZE) == 0) {
            const u64 size = last + 1 - start;
            std::scoped_lock lk{m_region_mutex};
            FreeReleasedRegions();
            if ((w[7] & SparseRegionFlag) == 0) {
                m_gpu_only_ranges[start] = size;
            }
            if ((w[7] & SparseRegionFlag) != 0 && LazySparseRegions()) {
                m_sparse_regions[start] = {
                    .size = size,
                    .blocks = std::vector<u8>(Common::DivCeil(size, SparseBlockSize)),
                };
                Nvidia::Devices::Nx2GpuMemoryRegistry::Get().CreateSparse(start, size);
                Tegra::Nx2SparseRegionCreated(start, size, SparseBlockSize);
                Tegra::Nx2AddSparseSpan(start, size);
                LOG_INFO(Service, "nx2:gpu 214 sparse region [{:#x}, {:#x}] backed as the GPU writes it",
                         start, last);
            } else if (LazyGpuOnlyRegions()) {
                m_sparse_regions[start] = {
                    .gpu_only = true,
                    .size = size,
                    .blocks = std::vector<u8>(Common::DivCeil(size, SparseBlockSize)),
                };
                Nvidia::Devices::Nx2GpuMemoryRegistry::Get().CreateSparse(start, size);
                Tegra::Nx2AddSparseSpan(start, size);
                LOG_INFO(Service, "nx2:gpu 214 GPU-only region [{:#x}, {:#x}] backed as it is written",
                         start, last);
            } else if (const auto address = BackGpuOnlyRegion(start, size)) {
                Nvidia::Devices::Nx2GpuMemoryRegistry::Get().MapAt(start, *address, size);
                LOG_INFO(Service, "nx2:gpu 214 GPU-only region [{:#x}, {:#x}] backed at {:#x} "
                                  "({} MiB of GPU-only memory in use, peak {} MiB)",
                         start, last, *address, m_gpu_only_bytes >> 20, m_gpu_only_peak >> 20);
            }
        } else {
            LOG_WARNING(Service, "nx2:gpu 214 unexpected region [{:#x}, {:#x}]", start, last);
        }
        EventFor(slot)->Signal(system.Kernel());
        IPC::ResponseBuilder rb{ctx, 2};
        rb.Push(ResultSuccess);
    }

    void SubDestroySparseRegion(HLERequestContext& ctx) {
        const auto* w = ctx.CommandBuffer();
        const u64 first = u64{w[3]} | (u64{w[4]} << 32);
        const u64 last = u64{w[5]} | (u64{w[6]} << 32);
        LOG_DEBUG(Service, "nx2:gpu 215 destroy sparse region [{:#x}, {:#x}] words {:#x} {:#x} {:#x} {:#x}",
                 first, last, w[1], w[2], w[7], w[8]);
        std::scoped_lock lk{m_region_mutex};
        FreeReleasedRegions();
        if (m_gpu_only_ranges.erase(first) != 0 && last > first) {
            DropGpuOnlyTiles(first, last - first + 1, false);
            m_shared_regions.erase(first);
            std::erase_if(m_shared_memory, [first](const auto& entry) { return entry.second == first; });
        }
        if (last > first) {
            if (const auto region = m_sparse_regions.find(first); region != m_sparse_regions.end()) {
                m_tile_bytes -= Core::Memory::YUZU_PAGESIZE *
                                static_cast<u64>(std::count(region->second.tile_pages.begin(),
                                                            region->second.tile_pages.end(), true));
                m_sparse_regions.erase(region);
                Tegra::Nx2SparseRegionDestroyed(first);
                Nvidia::Devices::Nx2GpuMemoryRegistry::Get().DestroySparse(first, last - first + 1);
            } else {
                Nvidia::Devices::Nx2GpuMemoryRegistry::Get().Unmap(first, last - first + 1);
            }
            std::shared_ptr<std::atomic<bool>> done;
            for (auto region = m_gpu_only_regions.lower_bound(first);
                 region != m_gpu_only_regions.end() && region->first <= last;) {
                if (region->first + region->second.size - 1 > last) {
                    ++region;
                    continue;
                }
                Nvidia::Devices::Nx2GpuMemoryRegistry::Get().ReleaseBacking(
                    region->second.cpu_address, region->second.size);
                if (!done) {
                    done = std::make_shared<std::atomic<bool>>(false);
                }
                m_released_regions.push_back({std::move(region->second), done});
                region = m_gpu_only_regions.erase(region);
            }
            if (done) {
                QueueBackingRelease(done);
            }
        }
        SignalAfterGpu(w[8]);
        IPC::ResponseBuilder rb{ctx, 2};
        rb.Push(ResultSuccess);
    }

    void SubSparseMap(HLERequestContext& ctx) {
        const auto* w = ctx.CommandBuffer();
        const u32 slot = w[14];
        const auto data = ctx.BufferDescriptorA().empty() ? std::span<const u8>{} : ctx.ReadBufferA(0);
        const size_t count = data.size() / sizeof(SparseMapRequest);
        std::vector<u8> kinds(count);
        {
            std::scoped_lock lk{m_region_mutex};
            FreeReleasedRegions();
            ++m_tile_calls;
            for (size_t i = 0; i < count; ++i) {
                SparseMapRequest request;
                std::memcpy(&request, data.data() + i * sizeof(SparseMapRequest), sizeof(request));
                kinds[i] = request.kind;
                ApplySparseMapRequest(request);
            }
            const auto now = std::chrono::steady_clock::now();
            if (count != 0 && (m_tile_requests == count ||
                               now - m_tile_log_time >= std::chrono::seconds{30})) {
                m_tile_log_time = now;
                LOG_INFO(Service, "nx2:gpu 216: {} calls, {} maps, {} unmaps; {} MiB of sparse tiles "
                                  "and {} MiB in GPU-only regions mapped, {} maps into regions that "
                                  "keep their own memory left out; {} MiB of sparse blocks backed, {} "
                                  "MiB released",
                         m_tile_calls, m_tile_maps, m_tile_unmaps, m_tile_bytes >> 20,
                         m_gpu_only_tile_bytes >> 20, m_tile_kept, m_sparse_backed_bytes >> 20,
                         m_sparse_released_bytes >> 20);
            }
        }
        if (!ctx.BufferDescriptorB().empty() && count != 0) {
            ctx.WriteBufferB(kinds.data(), kinds.size(), 0);
        }
        SignalAfterGpu(slot);
        TipcReplyWords(ctx, {static_cast<u32>(count), static_cast<u32>(u64{count} >> 32)});
    }

    static bool IsAllZero(const u8* data, size_t size) {
        size_t i = 0;
        for (; i + sizeof(u64) <= size; i += sizeof(u64)) {
            u64 word;
            std::memcpy(&word, data + i, sizeof(word));
            if (word != 0) {
                return false;
            }
        }
        for (; i < size; ++i) {
            if (data[i] != 0) {
                return false;
            }
        }
        return true;
    }

    void FreeReleasedRegions() {
        auto* const process = system.ApplicationProcess();
        std::erase_if(m_released_regions, [&](ReleasedRegion& released) {
            if (!released.done->load(std::memory_order_acquire)) {
                return false;
            }
            auto& region = released.region;
            if (process != nullptr &&
                R_FAILED(process->GetPageTable().UnmapPageGroup(
                    region.cpu_address, *region.pages, Kernel::KMemoryState::IoMemory))) {
                LOG_ERROR(Service, "nx2:gpu could not unmap GPU-only backing {:#x}+{:#x}",
                          region.cpu_address, region.size);
                return true;
            }
            region.pages->Close(system.Kernel());
            m_gpu_only_bytes -= region.size;
            return true;
        });
    }

    struct MappedBacking {
        u64 address;
        u64 size;
        std::unique_ptr<Kernel::KPageGroup> pages;
    };

    std::optional<MappedBacking> AllocateGpuOnlyBacking(u64 size, bool log_failure, bool clear) {
        using Core::Memory::YUZU_PAGESIZE;
        auto& kernel_core = system.Kernel();
        auto* const process = system.ApplicationProcess();
        if (process == nullptr) {
            return std::nullopt;
        }
        auto pg = std::make_unique<Kernel::KPageGroup>(
            kernel_core, std::addressof(kernel_core.GetSystemSystemResource().GetBlockInfoManager()));
        if (R_FAILED(kernel_core.MemoryManager().AllocateAndOpen(
                pg.get(), size / YUZU_PAGESIZE,
                Kernel::KMemoryManager::EncodeOption(Kernel::KMemoryManager::Pool::SystemNonSecure,
                                                     Kernel::KMemoryManager::Direction::FromBack)))) {
            if (log_failure) {
                LOG_ERROR(Service, "nx2:gpu 214 could not allocate {:#x} bytes", size);
            }
            return std::nullopt;
        }
        if (clear) {
            for (const auto& block : *pg) {
                system.DeviceMemory().buffer.ClearBackingRegion(
                    GetInteger(block.GetAddress()) - Core::DramMemoryMap::Base, block.GetSize(), 0);
            }
        }
        auto& page_table = process->GetPageTable();
        const u64 region_start = GetInteger(page_table.GetAliasCodeRegionStart());
        const u64 region_size = page_table.GetAliasCodeRegionSize();
        constexpr u64 Alignment = 0x200000;
        const u64 slots = region_size / Alignment;
        for (u64 i = 0; i < slots; ++i) {
            const u64 offset = ((m_alias_hint.load(std::memory_order_relaxed) + i) % slots) * Alignment;
            if (offset + size > region_size) {
                continue;
            }
            const Common::ProcessAddress address{region_start + offset};
            if (R_SUCCEEDED(page_table.MapPageGroup(address, *pg, Kernel::KMemoryState::IoMemory,
                                                    Kernel::KMemoryPermission::UserReadWrite))) {
                m_alias_hint.store((offset + Common::AlignUp(size, Alignment)) / Alignment,
                                   std::memory_order_relaxed);
                return MappedBacking{GetInteger(address), size, std::move(pg)};
            }
        }
        LOG_ERROR(Service, "nx2:gpu 214 no room for {:#x} bytes in the alias code region "
                           "[{:#x}, +{:#x})", size, region_start, region_size);
        pg->Close(kernel_core);
        return std::nullopt;
    }

    void RegisterGpuOnlyBacking(u64 gpu_address, MappedBacking&& backing) {
        if (const auto it = m_gpu_only_regions.find(gpu_address); it != m_gpu_only_regions.end()) {
            Nvidia::Devices::Nx2GpuMemoryRegistry::Get().Unmap(gpu_address, it->second.size);
            Nvidia::Devices::Nx2GpuMemoryRegistry::Get().ReleaseBacking(it->second.cpu_address,
                                                                        it->second.size);
            auto done = std::make_shared<std::atomic<bool>>(false);
            QueueBackingRelease(done);
            m_gpu_only_bytes -= it->second.size;
            m_released_regions.push_back({std::move(it->second), done});
            m_gpu_only_regions.erase(it);
        }
        m_gpu_only_regions[gpu_address] = {backing.address, backing.size, std::move(backing.pages)};
        m_gpu_only_bytes += backing.size;
        m_gpu_only_peak = (std::max)(m_gpu_only_peak, m_gpu_only_bytes);
    }

    std::optional<u64> BackGpuOnlyRegion(u64 gpu_address, u64 size) {
        auto backing = AllocateGpuOnlyBacking(size, true, false);
        if (!backing) {
            return std::nullopt;
        }
        const u64 address = backing->address;
        RegisterGpuOnlyBacking(gpu_address, std::move(*backing));
        return address;
    }

    void BackSparseWrite(u64 gpu_address, u64 size, const u8* data) {
        struct Pending {
            u64 region;
            u64 block;
        };
        std::vector<Pending> todo;
        const u64 end = gpu_address + size;
        auto for_regions = [&](auto&& fn) {
            auto it = m_sparse_regions.upper_bound(gpu_address);
            if (it != m_sparse_regions.begin()) {
                --it;
            }
            for (; it != m_sparse_regions.end() && it->first < end; ++it) {
                auto& [start, region] = *it;
                if (start + region.size <= gpu_address) {
                    continue;
                }
                fn(start, region, ((std::max)(gpu_address, start) - start) / SparseBlockSize,
                   ((std::min)(end, start + region.size) - 1 - start) / SparseBlockSize);
            }
        };
        bool waits_for_other = false;
        u64 zero_bytes = 0;
        {
            std::unique_lock lk{m_region_mutex};
            for_regions([&](u64 start, SparseRegion& region, u64 first, u64 last) {
                for (u64 block = first; block <= last; ++block) {
                    if (region.blocks[block] == BlockEmpty && region.tiles) {
                        region.blocks[block] = BlockWritten;
                        Tegra::Nx2SparseBlockWritten(start, block);
                    } else if (region.blocks[block] == BlockEmpty) {
                        const u64 block_begin = start + block * SparseBlockSize;
                        const u64 write_begin = (std::max)(gpu_address, block_begin);
                        const u64 write_end = (std::min)(
                            {end, block_begin + SparseBlockSize, start + region.size});
                        if (data != nullptr &&
                            IsAllZero(data + (write_begin - gpu_address), write_end - write_begin) &&
                            !Tegra::Nx2SparseBlockIsWritten(start, block)) {
                            zero_bytes += write_end - write_begin;
                            continue;
                        }
                        region.blocks[block] = BlockPending;
                        todo.push_back({start, block});
                    } else if (region.blocks[block] == BlockPending) {
                        waits_for_other = true;
                    }
                }
            });
        }
        if (zero_bytes != 0) {
            std::scoped_lock lk{m_region_mutex};
            const u64 before = m_sparse_zero_bytes;
            m_sparse_zero_bytes += zero_bytes;
            if (before == 0 || (before >> 28) != (m_sparse_zero_bytes >> 28)) {
                LOG_INFO(Service, "nx2:gpu {} MiB of zeros over unwritten sparse blocks left out "
                                  "(they read zero without memory)",
                         m_sparse_zero_bytes >> 20);
            }
        }
        for (const auto& [start, block] : todo) {
            u64 block_size = SparseBlockSize;
            {
                std::scoped_lock lk{m_region_mutex};
                const auto it = m_sparse_regions.find(start);
                if (it != m_sparse_regions.end()) {
                    block_size = (std::min)(SparseBlockSize, it->second.size - block * SparseBlockSize);
                }
            }
            auto backing = AllocateGpuOnlyBacking(block_size, false, true);
            bool stale = false;
            {
                std::scoped_lock lk{m_region_mutex};
                const auto it = m_sparse_regions.find(start);
                if (it == m_sparse_regions.end() || block >= it->second.blocks.size()) {
                    stale = true;
                } else if (it->second.tiles) {
                    stale = true;
                    it->second.blocks[block] = BlockWritten;
                    Tegra::Nx2SparseBlockWritten(start, block);
                } else if (!backing) {
                    auto& region = it->second;
                    region.blocks[block] = BlockFailed;
                    if (!region.warned) {
                        region.warned = true;
                        LOG_WARNING(Service, "nx2:gpu sparse region at {:#x}: pool exhausted, GPU writes "
                                             "to its unbacked blocks are dropped",
                                    start);
                    }
                } else {
                    const u64 block_address = start + block * SparseBlockSize;
                    const u64 address = backing->address;
                    it->second.blocks[block] = BlockBacked;
                    RegisterGpuOnlyBacking(block_address, std::move(*backing));
                    Nvidia::Devices::Nx2GpuMemoryRegistry::Get().BackSparse(block_address, address,
                                                                            block_size);
                    Tegra::Nx2SparseBlockWritten(start, block);
                    m_sparse_backed_bytes += block_size;
                    if (++m_sparse_blocks == 1 || (m_sparse_blocks % 64) == 0) {
                        LOG_INFO(Service, "nx2:gpu {} sparse blocks backed ({} MiB); {} MiB of GPU-only "
                                          "memory in use, peak {} MiB",
                                 m_sparse_blocks, m_sparse_backed_bytes >> 20, m_gpu_only_bytes >> 20,
                                 m_gpu_only_peak >> 20);
                    }
                }
            }
            m_region_cv.notify_all();
            if (stale && backing) {
                if (auto* const process = system.ApplicationProcess(); process != nullptr) {
                    process->GetPageTable().UnmapPageGroup(Common::ProcessAddress{backing->address},
                                                           *backing->pages,
                                                           Kernel::KMemoryState::IoMemory);
                }
                backing->pages->Close(system.Kernel());
            }
        }
        if (waits_for_other) {
            std::unique_lock lk{m_region_mutex};
            m_region_cv.wait(lk, [&] {
                bool pending = false;
                for_regions([&](u64, SparseRegion& region, u64 first, u64 last) {
                    for (u64 block = first; block <= last; ++block) {
                        pending |= region.blocks[block] == BlockPending;
                    }
                });
                return !pending;
            });
        }
    }

    static bool LazySparseRegions() {
        static const bool lazy = [] {
            const char* value = std::getenv("EDEN_NX2_SPARSE_LAZY");
            return value == nullptr || value[0] != '0';
        }();
        return lazy;
    }

    static bool LazyGpuOnlyRegions() {
        static const bool lazy = [] {
            const char* value = std::getenv("EDEN_NX2_GPU_ONLY_LAZY");
            return value == nullptr || value[0] != '0';
        }();
        return lazy;
    }

    static constexpr u32 SparseRegionFlag = 0x200;
    static constexpr u64 SparseBlockSize = 4ULL << 20;
    static constexpr u8 BlockEmpty = 0;
    static constexpr u8 BlockBacked = 1;
    static constexpr u8 BlockFailed = 2;
    static constexpr u8 BlockPending = 3;
    static constexpr u8 BlockWritten = 4;
    struct SparseRegion {
        bool gpu_only{};
        u64 size;
        std::vector<u8> blocks;
        bool warned{};
        bool tiles{};
        std::vector<bool> tile_pages;
    };
    std::map<u64, SparseRegion> m_sparse_regions;
    u64 m_sparse_blocks{};
    u64 m_sparse_backed_bytes{};
    u64 m_sparse_zero_bytes{};
    u64 m_sparse_released_bytes{};

    struct SparseMapRequest {
        u64 gpu_address;
        u64 size;
        u8 no_write;
        u8 cacheable;
        u8 unknown_12;
        u8 kind;
        u8 fallback_kind;
        u8 unknown_15;
        u16 padding_16;
        u32 memory_handle;
        u32 padding_1c;
        u64 offset;
    };
    static_assert(sizeof(SparseMapRequest) == 40);
    u64 m_tile_calls{};
    u64 m_tile_requests{};
    std::chrono::steady_clock::time_point m_tile_log_time{};
    u64 m_tile_maps{};
    u64 m_tile_unmaps{};
    u64 m_tile_kept{};
    u64 m_tile_bytes{};

    void ApplySparseMapRequest(const SparseMapRequest& request) {
        ++m_tile_requests;
        if (request.size == 0) {
            return;
        }
        const u64 gpu_address = request.gpu_address;
        const u64 size = request.size;
        if (size > std::numeric_limits<u64>::max() - gpu_address) {
            LOG_WARNING(Service, "nx2:gpu 216 [{:#x}, +{:#x}] wraps the address space", gpu_address,
                        size);
            return;
        }
        auto& registry = Nvidia::Devices::Nx2GpuMemoryRegistry::Get();
        auto it = m_sparse_regions.upper_bound(gpu_address);
        SparseRegion* region = nullptr;
        u64 start = 0;
        if (it != m_sparse_regions.begin()) {
            --it;
            if (size <= it->second.size && gpu_address - it->first <= it->second.size - size) {
                start = it->first;
                region = &it->second;
            }
        }
        if (const auto gpu_only = GpuOnlyRegionOf(gpu_address, size);
            gpu_only && region == nullptr) {
            ApplyGpuOnlyRequest(*gpu_only, request);
            return;
        }
        if (request.memory_handle == 0) {
            ++m_tile_unmaps;
            LOG_DEBUG(Service, "nx2:gpu 216 unmap [{:#x}, +{:#x}]", gpu_address, size);
            if (region != nullptr) {
                Tegra::Nx2SparseTilesMapped(start, gpu_address - start, size, false);
                registry.MapSparseTile(gpu_address, 0, size);
                MarkTiles(*region, gpu_address - start, size, false);
            } else {
                registry.Unmap(gpu_address, size);
            }
            return;
        }
        ++m_tile_maps;
        const auto memory = m_memory.find(request.memory_handle);
        if (memory == m_memory.end() || request.offset > memory->second.size || size > memory->second.size - request.offset) {
            LOG_WARNING(Service, "nx2:gpu 216 map [{:#x}, +{:#x}] of unknown memory {} offset {:#x}",
                        gpu_address, size, request.memory_handle, request.offset);
            return;
        }
        const u64 cpu_address = memory->second.address + request.offset;
        LOG_DEBUG(Service, "nx2:gpu 216 map [{:#x}, +{:#x}] -> memory {} offset {:#x} kind {:#x}",
                  gpu_address, size, request.memory_handle, request.offset, request.kind);
        if (region == nullptr) {
            registry.MapAt(gpu_address, cpu_address, size);
            return;
        }
        if (!region->tiles) {
            StartTiles(start, *region);
        }
        const u64 first_block = (gpu_address - start) / SparseBlockSize;
        const u64 last_block = (gpu_address + size - 1 - start) / SparseBlockSize;
        for (u64 block = first_block; block <= last_block; ++block) {
            if (region->blocks[block] == BlockEmpty) {
                region->blocks[block] = BlockWritten;
            }
            Tegra::Nx2SparseBlockWritten(start, block);
        }
        Tegra::Nx2SparseTilesMapped(start, gpu_address - start, size, true);
        registry.MapSparseTile(gpu_address, cpu_address, size);
        MarkTiles(*region, gpu_address - start, size, true);
    }

    std::optional<u64> GpuOnlyRegionOf(u64 gpu_address, u64 size) const {
        auto it = m_gpu_only_ranges.upper_bound(gpu_address);
        if (it == m_gpu_only_ranges.begin()) {
            return std::nullopt;
        }
        --it;
        if (size > it->second || gpu_address - it->first > it->second - size) {
            return std::nullopt;
        }
        return it->first;
    }

    void ApplyGpuOnlyRequest(u64 region, const SparseMapRequest& request) {
        auto& registry = Nvidia::Devices::Nx2GpuMemoryRegistry::Get();
        const u64 gpu_address = request.gpu_address;
        const u64 size = request.size;
        if (request.memory_handle == 0) {
            ++m_tile_unmaps;
            DropGpuOnlyTiles(gpu_address, size, true);
            return;
        }
        ++m_tile_maps;
        if (m_sparse_regions.contains(region)) {
            ++m_tile_kept;
            return;
        }
        if (m_shared_regions.contains(region)) {
            m_shared_memory[{request.memory_handle, request.offset}] = region;
            ++m_tile_kept;
            return;
        }
        const auto memory = m_memory.find(request.memory_handle);
        if (memory == m_memory.end() || request.offset > memory->second.size || size > memory->second.size - request.offset) {
            LOG_WARNING(Service, "nx2:gpu 216 map [{:#x}, +{:#x}] of unknown memory {} offset {:#x}",
                        gpu_address, size, request.memory_handle, request.offset);
            return;
        }
        if (const auto other = RegionSharing(request.memory_handle, request.offset, size, region)) {
            ++m_tile_kept;
            for (const u64 shared : {region, *other}) {
                if (m_shared_regions.insert(shared).second) {
                    const auto range = m_gpu_only_ranges.find(shared);
                    if (range != m_gpu_only_ranges.end()) {
                        DropGpuOnlyTiles(shared, range->second, true);
                    }
                    LOG_INFO(Service, "nx2:gpu GPU-only region at {:#x} shares memory with another: "
                                      "it keeps its own",
                             shared);
                }
            }
            return;
        }
        DropGpuOnlyTiles(gpu_address, size, false);
        registry.MapAt(gpu_address, memory->second.address + request.offset, size);
        m_gpu_only_tiles[gpu_address] = {size, region, request.memory_handle, request.offset};
        m_gpu_only_memory[{request.memory_handle, request.offset}] = {request.offset + size, region};
        m_gpu_only_tile_max = (std::max)(m_gpu_only_tile_max, size);
        m_gpu_only_tile_bytes += size;
    }

    std::optional<u64> RegionSharing(u32 handle, u64 offset, u64 size, u64 region) const {
        auto it = m_gpu_only_memory.lower_bound({handle, offset + size});
        while (it != m_gpu_only_memory.begin()) {
            --it;
            const auto& [key, value] = *it;
            const auto& [end, owner] = value;
            if (key.first != handle || key.second + m_gpu_only_tile_max <= offset) {
                break;
            }
            if (end > offset && owner != region) {
                return owner;
            }
        }
        if (const auto kept = m_shared_memory.find({handle, offset}); kept != m_shared_memory.end() &&
                                                                     kept->second != region) {
            return kept->second;
        }
        return std::nullopt;
    }

    std::optional<u64> OwnBackingOf(u64 gpu_address, u64 size) const {
        auto it = m_gpu_only_regions.upper_bound(gpu_address);
        if (it == m_gpu_only_regions.begin()) {
            return std::nullopt;
        }
        --it;
        if (size > it->second.size || gpu_address - it->first > it->second.size - size) {
            return std::nullopt;
        }
        return it->second.cpu_address + (gpu_address - it->first);
    }

    void DropGpuOnlyTiles(u64 gpu_address, u64 size, bool restore) {
        auto& registry = Nvidia::Devices::Nx2GpuMemoryRegistry::Get();
        auto it = m_gpu_only_tiles.upper_bound(gpu_address);
        if (it != m_gpu_only_tiles.begin()) {
            const auto previous = std::prev(it);
            if (previous->first + previous->second.size > gpu_address) {
                it = previous;
            }
        }
        while (it != m_gpu_only_tiles.end() && it->first < gpu_address + size) {
            const auto& [tile_address, tile] = *it;
            if (restore) {
                if (const auto backing = OwnBackingOf(tile_address, tile.size)) {
                    registry.MapAt(tile_address, *backing, tile.size);
                } else {
                    registry.Unmap(tile_address, tile.size);
                }
            }
            if (const auto owner = m_gpu_only_memory.find({tile.memory_handle, tile.offset});
                owner != m_gpu_only_memory.end() && owner->second.second == tile.region) {
                if (m_shared_regions.contains(tile.region)) {
                    m_shared_memory[owner->first] = tile.region;
                }
                m_gpu_only_memory.erase(owner);
            }
            m_gpu_only_tile_bytes -= tile.size;
            it = m_gpu_only_tiles.erase(it);
        }
    }

    void StartTiles(u64 start, SparseRegion& region) {
        using Core::Memory::YUZU_PAGESIZE;
        Tegra::Nx2SparseRegionTiled(start, region.size, SparseBlockSize);
        region.tiles = true;
        region.tile_pages.assign(Common::DivCeil(region.size, YUZU_PAGESIZE), false);
        std::shared_ptr<std::atomic<bool>> done;
        u64 released = 0;
        for (u64 block = 0; block < region.blocks.size(); ++block) {
            if (region.blocks[block] != BlockBacked) {
                continue;
            }
            region.blocks[block] = BlockWritten;
            const u64 block_address = start + block * SparseBlockSize;
            const auto backing = m_gpu_only_regions.find(block_address);
            if (backing == m_gpu_only_regions.end()) {
                continue;
            }
            Nvidia::Devices::Nx2GpuMemoryRegistry::Get().MapSparseTile(block_address, 0,
                                                                        backing->second.size);
            if (!done) {
                done = std::make_shared<std::atomic<bool>>(false);
            }
            released += backing->second.size;
            m_released_regions.push_back({std::move(backing->second), done});
            m_gpu_only_regions.erase(backing);
        }
        if (done) {
            QueueBackingRelease(done);
        }
        m_sparse_released_bytes += released;
        LOG_INFO(Service, "nx2:gpu sparse region at {:#x}: the game maps its tiles, {} MiB of blocks "
                          "released",
                 start, released >> 20);
    }

    void MarkTiles(SparseRegion& region, u64 offset, u64 size, bool mapped) {
        using Core::Memory::YUZU_PAGESIZE;
        if (!region.tiles) {
            return;
        }
        const u64 last = (std::min)(Common::DivCeil(offset + size, YUZU_PAGESIZE),
                                    static_cast<u64>(region.tile_pages.size()));
        for (u64 page = offset / YUZU_PAGESIZE; page < last; ++page) {
            if (region.tile_pages[page] != mapped) {
                region.tile_pages[page] = mapped;
                if (mapped) {
                    m_tile_bytes += YUZU_PAGESIZE;
                } else {
                    m_tile_bytes -= YUZU_PAGESIZE;
                }
            }
        }
    }

    u64 m_gpu_only_bytes{};
    u64 m_gpu_only_peak{};
    std::atomic<u64> m_alias_hint{};
    std::recursive_mutex m_region_mutex;
    std::condition_variable_any m_region_cv;

    struct GpuOnlyRegion {
        u64 cpu_address;
        u64 size;
        std::unique_ptr<Kernel::KPageGroup> pages;
    };
    struct ReleasedRegion {
        GpuOnlyRegion region;
        std::shared_ptr<std::atomic<bool>> done;
    };
    std::map<u64, GpuOnlyRegion> m_gpu_only_regions;
    std::map<u64, u64> m_gpu_only_ranges;
    struct GpuOnlyTile {
        u64 size;
        u64 region;
        u32 memory_handle;
        u64 offset;
    };
    std::map<u64, GpuOnlyTile> m_gpu_only_tiles;
    std::map<std::pair<u32, u64>, std::pair<u64, u64>> m_gpu_only_memory;
    std::map<std::pair<u32, u64>, u64> m_shared_memory;
    std::set<u64> m_shared_regions;
    u64 m_gpu_only_tile_max{};
    u64 m_gpu_only_tile_bytes{};
    std::vector<ReleasedRegion> m_released_regions;

    struct GpuMemory {
        u64 address;
        u64 size;
    };

    KernelHelpers::ServiceContext m_context;
    std::array<Kernel::KEvent*, NumIds> m_events{};
    std::map<u32, GpuMemory> m_memory;
    u32 m_next_memory_handle{1};
    std::array<bool, 64> m_devices{};

    void HintColdBacking() {
        const auto mode = Common::ColdHintModeInEffect();
        if (mode == Settings::ColdHintMode::Off) {
            m_cold_hinted.clear();
            return;
        }
        const bool marking_only =
            mode == Settings::ColdHintMode::WhenRamIsLow && !Common::MemoryIsLow();
        struct Range {
            u64 physical_offset;
            u64 virtual_address;
            u64 size;
        };
        std::vector<Range> ranges;
        {
            std::scoped_lock lk{m_region_mutex};
            std::set<std::pair<u64, const void*>> present;
            for (const auto& [gpu_address, region] : m_gpu_only_regions) {
                const std::pair<u64, const void*> id{gpu_address, region.pages.get()};
                present.insert(id);
                if (marking_only && m_cold_hinted.contains(id)) {
                    continue;
                }
                m_cold_hinted.insert(id);
                u64 virtual_address = region.cpu_address;
                for (const auto& block : *region.pages) {
                    ranges.push_back({GetInteger(block.GetAddress()) - Core::DramMemoryMap::Base,
                                      virtual_address, block.GetSize()});
                    virtual_address += block.GetSize();
                }
            }
            std::erase_if(m_cold_hinted, [&](const auto& id) { return !present.contains(id); });
        }
        const auto begin = std::chrono::steady_clock::now();
        u64 marked{};
        u64 paged{};
        auto& buffer = system.DeviceMemory().buffer;
        for (const Range& range : ranges) {
            const auto action =
                buffer.HintCold(range.physical_offset, range.size, range.virtual_address);
            (action == Common::ColdHintAction::PagedOut ? paged : marked) +=
                action == Common::ColdHintAction::None ? 0 : range.size;
        }
        if (marked != 0 || paged != 0) {
            LOG_INFO(Service, "Cold hints for GPU-only regions: {} MiB marked cold, {} MiB paged "
                              "out, {:.1f} ms",
                     marked >> 20, paged >> 20,
                     std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                               begin)
                         .count());
        }
    }
    std::set<std::pair<u64, const void*>> m_cold_hinted;
    std::jthread m_cold_hint_thread{[this](std::stop_token stop) {
        Common::SetCurrentThreadName("nx2:ColdHint");
        Common::SetCurrentThreadPriority(Common::ThreadPriority::Low);
        while (!stop.stop_requested()) {
            for (int i = 0; i < 30 && !stop.stop_requested(); ++i) {
                std::this_thread::sleep_for(std::chrono::seconds{1});
            }
            if (!stop.stop_requested()) {
                HintColdBacking();
            }
        }
    }};
};

struct Nx2NativeObjects {
    MkwMovieActivity mkw_movie_activity;
    struct Memory {
        u64 size{};
        u64 address{};
    };
    struct Image {
        u32 memory{};
        std::array<u32, 16> preference{};
        u64 size{};
        u32 count{1};
        u64 offset{};
        bool window_pool{};
        bool decoder{};
        bool gpu_read{};
        u32 gpu_maps{};
        bool mapped_here{};
    };
    std::mutex mutex;
    std::map<u32, Memory> memories;
    std::map<u32, Image> images;
    u32 next_memory{1};
    u32 next_image{1};
};

inline std::optional<Nx2NativeImageInfo> Nx2DescribeNativeImage(Nx2NativeObjects& objects,
                                                                u32 handle) {
    std::scoped_lock lk{objects.mutex};
    if (const auto decoder = objects.images.find(handle);
        decoder != objects.images.end() && decoder->second.decoder) {
        auto& image = decoder->second;
        const auto memory = objects.memories.find(image.memory);
        if (memory == objects.memories.end() || memory->second.address == 0 ||
            image.offset > memory->second.size || image.size > memory->second.size - image.offset) {
            LOG_WARNING(Service, "nx2:gsv decoder image {}: memory {} is not bound or too small",
                        handle, image.memory);
            return std::nullopt;
        }
        image.gpu_read = true;
        Nx2NativeImageInfo info;
        info.address = memory->second.address;
        info.size = image.size;
        info.descriptor[0] = 1;
        info.descriptor[2] = image.preference[2];
        info.descriptor[8] = 0x01000001;
        info.descriptor[9] = 1;
        info.descriptor[10] = static_cast<u32>(image.offset);
        info.descriptor[11] = static_cast<u32>(image.size);
        return info;
    }
    auto it = objects.images.upper_bound(handle);
    if (it == objects.images.begin()) {
        LOG_WARNING(Service, "nx2:gsv native image {} is not in the table", handle);
        return std::nullopt;
    }
    --it;
    const auto& image = it->second;
    const u64 index = handle - it->first;
    if (index >= image.count || image.size == 0 || image.decoder ||
        index > (std::numeric_limits<u64>::max() - image.offset) / image.size) {
        LOG_WARNING(Service, "nx2:gsv native image {} is not a user image of pool {} (count {})",
                    handle, it->first, image.count);
        return std::nullopt;
    }
    const u64 image_offset = image.offset + index * image.size;
    const auto layout = Nx2CalculateImageLayout(image.preference.data());
    const auto memory_it = objects.memories.find(image.memory);
    if (memory_it == objects.memories.end() || memory_it->second.address == 0) {
        LOG_WARNING(Service, "nx2:gsv native image {}: memory {} is not bound", handle, image.memory);
        return std::nullopt;
    }
    if (layout.size != image.size || image_offset > memory_it->second.size ||
        layout.size > memory_it->second.size - image_offset) {
        LOG_WARNING(Service, "nx2:gsv native image {} ({:#x}+{:#x}) does not fit memory {} ({:#x})",
                    handle, image_offset, layout.size, image.memory, memory_it->second.size);
        return std::nullopt;
    }
    Nx2NativeImageInfo info;
    info.address = memory_it->second.address + image_offset;
    info.size = layout.size;
    info.descriptor[0] = 1;
    info.descriptor[1] = image.preference[1];
    info.descriptor[2] = image.preference[2];
    info.descriptor[4] = layout.block_height_log2;
    info.descriptor[5] = static_cast<u32>(layout.pitch / 64);
    info.descriptor[8] = 1;
    info.descriptor[9] = 1;
    info.descriptor[11] = static_cast<u32>(layout.size);
    return info;
}

class INx2ChatGsvSession final : public ServiceFramework<INx2ChatGsvSession> {
public:
    explicit INx2ChatGsvSession(Core::System& system_)
        : ServiceFramework{system_, "nx2:chat:gsv"}, m_context{system_, "nx2:chat:gsv"} {
        RegisterHandlersTipc({
            {1, &INx2ChatGsvSession::GetEventId, "GetEventId (guessed)"},
            {11, &INx2ChatGsvSession::GetEvent, "GetEvent (guessed)"},
        });
    }

    ~INx2ChatGsvSession() override {
        for (auto& [id, event] : m_events) {
            m_context.CloseEvent(event);
        }
    }

private:
    void GetEventId(HLERequestContext& ctx) {
        LOG_WARNING(Service, "(STUBBED) nx2:chat:gsv TIPC 1, returning id 0");
        TipcReplyWords(ctx, {0});
    }

    void GetEvent(HLERequestContext& ctx) {
        const u32 id = ctx.CommandBuffer()[2];
        LOG_WARNING(Service, "(STUBBED) nx2:chat:gsv TIPC 11 id={}, returning an event", id);
        auto*& event = m_events[id];
        if (event == nullptr) {
            event = m_context.CreateEvent(fmt::format("nx2:chat:gsv:Event{}", id));
        }
        IPC::ResponseBuilder rb{ctx, 2, 1, 0};
        rb.Push(ResultSuccess);
        rb.PushCopyObjects(ctx, event->GetReadableEvent());
    }

    KernelHelpers::ServiceContext m_context;
    std::map<u32, Kernel::KEvent*> m_events;
};

class INx2CameraSession final : public ServiceFramework<INx2CameraSession> {
public:
    explicit INx2CameraSession(Core::System& system_) : ServiceFramework{system_, "nx2:camera"} {
        RegisterHandlersTipc({
            {3, &INx2CameraSession::Stub, "Unknown3 (camera name \"Default\")"},
            {21, &INx2CameraSession::Stub, "Unknown21 (camera name \"Default\")"},
            {29, &INx2CameraSession::Stub, "Unknown29 (u32 0x180, polled every frame)"},
        });
    }

private:
    void Stub(HLERequestContext& ctx) {
        const u32 command = ctx.GetCommand();
        if (m_logged.insert(command).second) {
            LOG_WARNING(Service, "(STUBBED) nx2:camera TIPC {} [2]={:#x} [3]={:#x}, returning success",
                        command, ctx.CommandBuffer()[2], ctx.CommandBuffer()[3]);
        }
        IPC::ResponseBuilder rb{ctx, 2};
        rb.Push(ResultSuccess);
    }

    std::set<u32> m_logged;
};

class INx2GpuTimeSession final : public ServiceFramework<INx2GpuTimeSession> {
public:
    explicit INx2GpuTimeSession(Core::System& system_) : ServiceFramework{system_, "nx2:gputime"} {
        RegisterHandlersTipc({
            {0, &INx2GpuTimeSession::Echo, "Check"},
            {11, &INx2GpuTimeSession::QueryApplicationGpuTimeSpan, "QueryApplicationGpuTimeSpan"},
        });
    }

private:
    void Echo(HLERequestContext& ctx) {
        TipcHandshake(ctx, "nx2:gputime");
    }

    void QueryApplicationGpuTimeSpan(HLERequestContext& ctx) {
        const u32* w = ctx.CommandBuffer();
        if (!m_logged) {
            m_logged = true;
            LOG_WARNING(Service, "(STUBBED) nx2:gputime TIPC 11 args {:#x} {:#x}, returning 0 ns",
                        u64{w[2]} | (u64{w[3]} << 32), u64{w[4]} | (u64{w[5]} << 32));
        }
        TipcReplyWords(ctx, {0, 0});
    }

    bool m_logged{};
};

struct Nx2DecoderImageLayout {
    u32 code;
    u32 width;
    u32 height;
    Tegra::Host1x::Nx2PictureFormat format;
    u64 pitch;
    u64 chroma_offset;
    u64 size;
};

inline Nx2DecoderImageLayout Nx2CalculateDecoderImageLayout(const u32* preference) {
    using Tegra::Host1x::Nx2PictureFormat;
    Nx2DecoderImageLayout layout{};
    layout.code = preference[1];
    layout.width = (preference[2] & 0xFFFF) + 1;
    layout.height = (preference[2] >> 16) + 1;
    switch (layout.code) {
    case 1:
    case 4:
        layout.format = Nx2PictureFormat::Nv12;
        break;
    case 2:
    case 5:
        layout.format = Nx2PictureFormat::Bgra8;
        break;
    default:
        layout.format = Nx2PictureFormat::Rgba8;
        break;
    }
    const bool nv12 = layout.format == Nx2PictureFormat::Nv12;
    constexpr u64 BlockRows = 128;
    layout.pitch = Common::AlignUp(u64{layout.width} * (nv12 ? 1 : 4), 64);
    layout.chroma_offset = layout.pitch * Common::AlignUp(u64{layout.height}, BlockRows);
    layout.size = layout.chroma_offset +
                  (nv12 ? layout.pitch * Common::AlignUp((u64{layout.height} + 1) / 2, BlockRows) : 0);
    return layout;
}

class INx2Vi2Session final : public ServiceFramework<INx2Vi2Session> {
public:
    explicit INx2Vi2Session(Core::System& system_, std::shared_ptr<Nx2NativeObjects> objects_)
        : ServiceFramework{system_, "nx2:vi2"}, m_context{system_, "nx2:vi2"},
          m_objects{std::move(objects_)} {
        RegisterHandlersTipc({
            {0, &INx2Vi2Session::Handshake, "Handshake"},
            {1, &INx2Vi2Session::ReturnOne, "Unknown1"},
            {3, &INx2Vi2Session::ReturnOne, "GetDisplayCount (guessed)"},
            {5, &INx2Vi2Session::GetTimestampRecorderCount, "GetTimestampRecorderCount (guessed)"},
            {11, &INx2Vi2Session::ReturnEvent, "Unknown11"},
            {31, &INx2Vi2Session::AcquireNativeEvent, "AcquireNativeEvent"},
            {32, &INx2Vi2Session::DuplicateNativeEvent, "DuplicateNativeEvent"},
            {261, &INx2Vi2Session::BindVsync, "BindDisplayVsyncEvent"},
            {262, &INx2Vi2Session::UnbindNativeEvent, "UnbindDisplayVsyncEvent"},
            {263, &INx2Vi2Session::BindChange, "BindDisplayRefreshRateEvent"},
            {264, &INx2Vi2Session::UnbindNativeEvent, "UnbindDisplayRefreshRateEvent"},
            {265, &INx2Vi2Session::BindChange, "BindDisplayHdrStatusEvent"},
            {266, &INx2Vi2Session::UnbindNativeEvent, "UnbindDisplayHdrStatusEvent"},
            {267, &INx2Vi2Session::BindChange, "BindDisplayHdrPaperWhiteEvent"},
            {268, &INx2Vi2Session::UnbindNativeEvent, "UnbindDisplayHdrPaperWhiteEvent"},
            {269, &INx2Vi2Session::BindChange, "BindDisplayBufferMaxResolutionEvent"},
            {270, &INx2Vi2Session::UnbindNativeEvent, "UnbindDisplayBufferMaxResolutionEvent"},
            {271, &INx2Vi2Session::BindChange, "BindDisplayModeCapabilityEvent"},
            {272, &INx2Vi2Session::UnbindNativeEvent, "UnbindDisplayModeCapabilityEvent"},
            {103, &INx2Vi2Session::QueryDisplayRefreshRate, "QueryDisplayRefreshRate"},
            {104, &INx2Vi2Session::QueryDisplayHdrStatus, "QueryDisplayHdrStatus"},
            {105, &INx2Vi2Session::QueryDisplayHdrPaperWhite, "QueryDisplayHdrPaperWhite"},
            {212, &INx2Vi2Session::GetLayerBufferBits, "GetLayerBufferBits"},
            {106, &INx2Vi2Session::GetBufferMaxResolution, "GetBufferMaxResolution"},
            {228, &INx2Vi2Session::CancelClientBuffer, "CancelClientBuffer"},
            {229, &INx2Vi2Session::PresentClientBuffer, "PresentClientBuffer"},
            {13, &INx2Vi2Session::StubReplyZeroed, "Unknown13"},
            {51, &INx2Vi2Session::StubReplyZeroed, "Unknown51"},
            {101, &INx2Vi2Session::StubReplyZeroed, "Unknown101"},
            {102, &INx2Vi2Session::StubReplyZeroed, "Unknown102"},
            {107, &INx2Vi2Session::StubReplyZeroed, "Unknown107"},
            {108, &INx2Vi2Session::StubReplyZeroed, "Unknown108"},
            {111, &INx2Vi2Session::StubReplyZeroed, "Unknown111"},
            {112, &INx2Vi2Session::StubReplyZeroed, "Unknown112"},
            {113, &INx2Vi2Session::StubReplyZeroed, "Unknown113"},
            {201, &INx2Vi2Session::StubReplyZeroed, "Unknown201"},
            {202, &INx2Vi2Session::StubReplyZeroed, "Unknown202"},
            {230, &INx2Vi2Session::StubReplyZeroed, "Unknown230"},
            {231, &INx2Vi2Session::StubReplyZeroed, "Unknown231"},
            {232, &INx2Vi2Session::StubReplyZeroed, "Unknown232"},
            {251, &INx2Vi2Session::StubReplyZeroed, "Unknown251"},
            {252, &INx2Vi2Session::StubReplyZeroed, "Unknown252"},
            {261, &INx2Vi2Session::StubReplyZeroed, "Unknown261"},
            {262, &INx2Vi2Session::StubReplyZeroed, "Unknown262"},
            {263, &INx2Vi2Session::StubReplyZeroed, "Unknown263"},
            {264, &INx2Vi2Session::StubReplyZeroed, "Unknown264"},
            {265, &INx2Vi2Session::StubReplyZeroed, "Unknown265"},
            {266, &INx2Vi2Session::StubReplyZeroed, "Unknown266"},
            {267, &INx2Vi2Session::StubReplyZeroed, "Unknown267"},
            {268, &INx2Vi2Session::StubReplyZeroed, "Unknown268"},
            {269, &INx2Vi2Session::StubReplyZeroed, "Unknown269"},
            {270, &INx2Vi2Session::StubReplyZeroed, "Unknown270"},
            {271, &INx2Vi2Session::StubReplyZeroed, "Unknown271"},
            {272, &INx2Vi2Session::StubReplyZeroed, "Unknown272"},
            {301, &INx2Vi2Session::StubReplyZeroed, "Unknown301"},
            {302, &INx2Vi2Session::StubReplyZeroed, "Unknown302"},
            {351, &INx2Vi2Session::StubReplyZeroed, "Unknown351"},
            {352, &INx2Vi2Session::StubReplyZeroed, "Unknown352"},
            {353, &INx2Vi2Session::StubReplyZeroed, "Unknown353"},
            {354, &INx2Vi2Session::StubReplyZeroed, "Unknown354"},
            {355, &INx2Vi2Session::StubReplyZeroed, "Unknown355"},
            {356, &INx2Vi2Session::StubReplyZeroed, "Unknown356"},
            {358, &INx2Vi2Session::StubReplyZeroed, "Unknown358"},
            {359, &INx2Vi2Session::StubReplyZeroed, "Unknown359"},
        });
    }

    ~INx2Vi2Session() override {
        if (m_release_timer) {
            system.CoreTiming().UnscheduleEvent(m_release_timer);
            auto& syncpoints = system.Host1x().GetSyncpointManager();
            while (static_cast<s32>(m_release_value -
                                    syncpoints.GetGuestSyncpointValue(m_release_syncpoint)) > 0) {
                syncpoints.IncrementGuest(m_release_syncpoint);
            }
            NvdrvSyncpoints().FreeSyncpoint(m_release_syncpoint);
        }
        {
            std::scoped_lock lk{m_vsync->mutex};
            m_vsync->events.clear();
        }
        if (m_vsync_timer) {
            system.CoreTiming().UnscheduleEvent(m_vsync_timer);
        }
        {
            std::scoped_lock lk{m_frame_waiter->mutex};
            m_frame_waiter->alive = false;
            m_frame_waiter->event = nullptr;
        }
        for (auto* event : m_events) {
            m_context.CloseEvent(event);
        }
    }

    bool CaptureSaveState(SaveStateBlob& out) override {
        Core::SaveState::ServiceBlobs::Nx2Vi2State state{};
        state.release_syncpoint = m_release_syncpoint;
        state.release_value = m_release_value;
        state.release_time_ns = m_release_time.count();
        state.release_queued = m_release_queued;
        state.swap_word = m_swap_word;
        state.presents = m_presents;
        state.previous_fence_id = m_previous_fence_id;
        state.previous_fence_value = m_previous_fence_value;
        state.next_core_vblank_ns = m_next_core_vblank.count();
        auto ar = Common::SaveState::Archive::ForWrite();
        if (!state.Serialize(ar)) {
            return false;
        }
        out.kind = Core::SaveState::ServiceBlobs::KindNx2Vi2;
        out.data = ar.TakeBuffer();
        return true;
    }

    SameBootPolicy SaveStateSameBootPolicy() const override {
        return SameBootPolicy::Restore;
    }

    bool RestoreSaveStateSameBoot(const SaveStateBlob& blob) override {
        if (blob.kind != Core::SaveState::ServiceBlobs::KindNx2Vi2) {
            return false;
        }
        Core::SaveState::ServiceBlobs::Nx2Vi2State state{};
        auto ar = Common::SaveState::Archive::ForRead(blob.data);
        if (!state.Serialize(ar)) {
            return false;
        }
        if (state.release_syncpoint != m_release_syncpoint) {
            LOG_ERROR(Service, "nx2:vi2 same-boot load: release syncpoint {} saved, {} now",
                      state.release_syncpoint, m_release_syncpoint);
            return false;
        }
        const auto now = system.CoreTiming().GetGlobalTimeNs();
        const auto live_presents = m_presents;
        m_release_value = state.release_value;
        m_release_queued = state.release_queued;
        m_swap_word = state.swap_word;
        m_presents = state.presents;
        m_previous_fence_id = state.previous_fence_id;
        m_previous_fence_value = state.previous_fence_value;
        const auto live_release = m_release_time;
        const auto live_vblank = m_next_core_vblank;
        m_release_time = std::chrono::nanoseconds{state.release_time_ns};
        m_next_core_vblank = std::chrono::nanoseconds{state.next_core_vblank_ns};
        m_rebase_vblank.store(true);
        LOG_INFO(Service,
                 "nx2:vi2 same-boot load: present #{} -> #{}, release value {}; release time "
                 "{} -> {} ms, next vblank {} -> {} ms (clock {} ms)",
                 live_presents, m_presents, m_release_value, live_release.count() / 1'000'000,
                 m_release_time.count() / 1'000'000, live_vblank.count() / 1'000'000,
                 m_next_core_vblank.count() / 1'000'000, now.count() / 1'000'000);
        return true;
    }

    bool RestoreSaveState(const SaveStateBlob& blob) override {
        if (blob.kind != Core::SaveState::ServiceBlobs::KindNx2Vi2 || m_release_timer ||
            m_presents != 0) {
            return false;
        }
        Core::SaveState::ServiceBlobs::Nx2Vi2State state{};
        auto ar = Common::SaveState::Archive::ForRead(blob.data);
        if (!state.Serialize(ar)) {
            return false;
        }
        if (state.release_syncpoint != ~0U) {
            if (!NvdrvSyncpoints().IsSyncpointAllocated(state.release_syncpoint)) {
                LOG_ERROR(Service, "nx2:vi2 save state: release syncpoint {} is not allocated",
                          state.release_syncpoint);
                return false;
            }
            m_release_syncpoint = state.release_syncpoint;
            m_release_timer = MakeReleaseTimer();
        }
        m_release_value = state.release_value;
        m_release_time = std::chrono::nanoseconds{state.release_time_ns};
        m_release_queued = state.release_queued;
        m_swap_word = state.swap_word;
        m_presents = state.presents;
        m_previous_fence_id = state.previous_fence_id;
        m_previous_fence_value = state.previous_fence_value;
        m_next_core_vblank = std::chrono::nanoseconds{state.next_core_vblank_ns};
        LOG_INFO(Service,
                 "nx2:vi2 save state: release syncpoint {} value {}, present #{}, swap word {:#x}",
                 m_release_syncpoint, m_release_value, m_presents, m_swap_word);
        return true;
    }

private:
    void Handshake(HLERequestContext& ctx) {
        TipcHandshake(ctx, "nx2:vi2");
    }

    void PresentClientBuffer(HLERequestContext& ctx) {
        const auto* w = ctx.CommandBuffer();
        ++m_presents;
        VideoCommon::Nx2GpuLatency::NotePresent();
        Core::g_nx2_present_count.fetch_add(1, std::memory_order_relaxed);
        if (Core::Det::Enabled()) {
            Core::Det::OnPresent(system);
        }
        if (m_presents <= 4 || (m_presents % 600) == 0) {
            LOG_INFO(Service, "nx2:vi2 229 present #{} token={:#x} slot={} image={}", m_presents,
                     u64{w[2]} | (u64{w[3]} << 32), w[4], w[5]);
        }
        static const int frames_ahead_setting = [] {
            const char* value = std::getenv("EDEN_NX2_FRAMES_AHEAD");
            return value == nullptr ? -1 : value[0] == '1' ? 1 : 0;
        }();
        const u64 app_program_id = system.GetApplicationProcessProgramID();
        const bool ahead_start =
            frames_ahead_setting == 1 ||
            (frames_ahead_setting == -1 &&
             app_program_id == Common::GameIds::XenobladeChronicles2ProgramId);
        int frames_ahead = Settings::GetDebugKnobAt(1) != ahead_start
                               ? 1
                               : (ahead_start ? -1 : frames_ahead_setting);
        if (frames_ahead == -1 && (app_program_id == Common::GameIds::DonkeyKongBananzaProgramId ||
                                   app_program_id == Common::GameIds::OcarinaOfTimeProgramId ||
                                   app_program_id == Settings::SplatoonRaidersProgramId)) {
            frames_ahead = 0;
        }
        const auto entered = std::chrono::steady_clock::now();
        m_host_while_suspended = frames_ahead != 0;
        if (frames_ahead == 1 || (frames_ahead == -1 && !WaitForFrame(~w[22], w[24], true))) {
            LOG_DEBUG(Service, "nx2:vi2 present #{} fence ({}, {:#x}), waiting for ({}, {:#x}); now {:#x}",
                      m_presents, ~w[22], w[24], m_previous_fence_id, m_previous_fence_value,
                      ~w[22] < 192 ? system.Host1x().GetSyncpointManager().GetGuestSyncpointValue(~w[22]) : 0U);
            const bool gpu_behind = frames_ahead == 1 && m_previous_fence_id < 192 &&
                                    !system.Host1x().GetSyncpointManager().IsReadyGuest(
                                        m_previous_fence_id, m_previous_fence_value);
            WaitForFrame(m_previous_fence_id, m_previous_fence_value);
            if (gpu_behind) {
                WaitForFrame(~w[22], w[24]);
            }
        } else if (frames_ahead == 0) {
            static const bool back_wait_start = [] {
                const char* value = std::getenv("EDEN_NX2_BACK_WAIT");
                return value != nullptr && value[0] == '1';
            }();
            if (VideoCommon::Nx2Knob::Live(back_wait_start, VideoCommon::Nx2Knob::BackWait)) {
                WaitForBackThread();
                WaitForFrame(m_previous_fence_id, m_previous_fence_value);
            } else {
                WaitForFrame(~w[22], w[24]);
            }
        }
        m_previous_fence_id = ~w[22];
        m_previous_fence_value = w[24];
        const auto waited = std::chrono::steady_clock::now();
        if (VideoCommon::Nx2Timeline::Enabled()) {
            const u64 now = VideoCommon::Nx2Timeline::Now();
            const u64 entered_ns =
                now - static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                           waited - entered)
                                           .count());
            m_timeline.OnPresent(entered_ns, now, [](u64 frames, double lists, double words,
                                                     double frame, double guest_first,
                                                     double last_submit, double lag_front,
                                                     double lag_back, double wake, double waited_ms,
                                                     double front_busy, double back_busy) {
                LOG_INFO(Service,
                         "nx2 timeline ({} frames): frame {:.2f} ms; {:.1f} lists, {:.0f} entries; "
                         "first submit {:.2f} ms after the previous present, last {:.2f} ms before "
                         "this one; front done {:+.2f} ms and back done {:+.2f} ms vs the present; "
                         "fence wake {:.2f} ms after the back; waited {:.2f} ms; front CPU "
                         "{:.2f} ms, back CPU {:.2f} ms per frame",
                         frames, frame, lists, words, guest_first, last_submit, lag_front, lag_back,
                         wake, waited_ms, front_busy, back_busy);
            });
        }
        Composite(w[5], ~w[22], w[24], w[7], w[8]);
        const auto composited = std::chrono::steady_clock::now();
        const auto release = PresentQueue() ? QueueRelease(w[12]) : std::array<u32, 4>{};
        if (PresentQueue()) {
            ReleaseBackstop();
        } else {
            PaceToVblank(w[12]);
        }
        const auto paced = std::chrono::steady_clock::now();
        VideoCommon::Nx2Spikes::OnPresent(entered, waited, composited, paced);
        Nx2Sampler::NotePresent();
        if (const auto* const process = system.ApplicationProcess(); process != nullptr) {
            if (const u64 address = process->GetOotDeltaAddress(); address != 0) {
                system.ApplicationMemory().Write32(
                    address, std::bit_cast<u32>(m_oot_frame_delta.Update(entered)));
            }
            m_frame_interval_driver.Update(system.ApplicationMemory(), *process, entered);
        }
        {
            using us = std::chrono::microseconds;
            const auto to_us = [](auto d) -> long long {
                return std::chrono::duration_cast<us>(d).count();
            };
            m_stats.fence_us += to_us(waited - entered);
            m_stats.composite_us += to_us(composited - waited);
            m_stats.pace_us += to_us(paced - composited);
            m_stats.max_fence_us = (std::max<long long>)(m_stats.max_fence_us, static_cast<long long>(to_us(waited - entered)));
            if (const u32 fence_id = ~w[22]; fence_id < 192 &&
                !system.Host1x().GetSyncpointManager().IsReadyGuest(fence_id, w[24])) {
                ++m_stats.ran_ahead;
            }
            if (m_stats.last_present != std::chrono::steady_clock::time_point{}) {
                const long long frame = to_us(entered - m_stats.last_present);
                m_stats.frame_us += frame;
                m_stats.max_frame_us = (std::max)(m_stats.max_frame_us, frame);
                m_stats.hitches += frame > 100'000 ? 1 : 0;
            }
            m_stats.last_present = entered;
            if (++m_stats.presents == 600) {
                LOG_INFO(Service,
                         "nx2:vi2 last 600 presents: frame {} us (max {}, {} over 100 ms), "
                         "blocked on the GPU fence {} us (max {}), composite {} us, vblank "
                         "pacing {} us, {} ran a frame ahead, {} held by the release backstop",
                         m_stats.frame_us / 599, m_stats.max_frame_us, m_stats.hitches,
                         m_stats.fence_us / 600, m_stats.max_fence_us, m_stats.composite_us / 600,
                         m_stats.pace_us / 600, m_stats.ran_ahead, m_stats.release_backstops);
                VideoCommon::Nx2Hazard::LogSummary();
                m_stats = {.last_present = entered};
            }
        }
        constexpr u64 AvailableSlots = 0x7fff;
        TipcReplyWords(ctx, {static_cast<u32>(AvailableSlots),
                             static_cast<u32>(AvailableSlots >> 32), release[0], release[1],
                             release[2], release[3]});
    }

    bool PresentQueue() const {
        static const char* const forced = std::getenv("EDEN_NX2_PRESENT_QUEUE");
        const bool enabled =
            forced != nullptr ? forced[0] != '0'
                              : system.GetApplicationProcessProgramID() !=
                                    Common::GameIds::OcarinaOfTimeProgramId;
        return enabled && Settings::values.use_multi_core.GetValue();
    }

    static constexpr u32 ReleaseBackstopDepth = 4;
    void ReleaseBackstop() {
        if (++m_release_queued <= ReleaseBackstopDepth) {
            return;
        }
        auto& syncpoints = system.Host1x().GetSyncpointManager();
        const u32 target = m_release_value - ReleaseBackstopDepth;
        if (syncpoints.IsReadyGuest(m_release_syncpoint, target)) {
            return;
        }
        ++m_stats.release_backstops;
        if (!m_release_backstop_logged) {
            m_release_backstop_logged = true;
            LOG_WARNING(Service,
                        "nx2:vi2 present #{} is more than {} presents ahead of its display release "
                        "fences: the game may ignore them; pacing the present instead",
                        m_presents, ReleaseBackstopDepth);
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{250};
        while (!syncpoints.IsReadyGuest(m_release_syncpoint, target) &&
               std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::microseconds{200});
        }
    }
    u32 m_release_queued{};
    bool m_release_backstop_logged{};

    Nvidia::NvCore::SyncpointManager& NvdrvSyncpoints() {
        return system.ServiceManager()
            .GetService<Nvidia::NVDRV>("nvdrv", true)
            ->GetModule()
            ->GetContainer()
            .GetSyncpointManager();
    }

    std::array<u32, 4> QueueRelease(u32 timing) {
        if (m_release_syncpoint == ~0U) {
            m_release_syncpoint = NvdrvSyncpoints().AllocateSyncpoint(true);
            m_release_value = system.Host1x().GetSyncpointManager().GetGuestSyncpointValue(
                m_release_syncpoint);
            m_release_timer = MakeReleaseTimer();
            LOG_INFO(Service, "nx2:vi2 display release syncpoint {}", m_release_syncpoint);
        }
        const u32 swap_interval = SwapInterval(timing);
        const u32 hz = timing & 0xffff;
        const u32 refresh_rate = hz >= 30 && hz <= 240 ? hz : 60;
        if (timing != std::exchange(m_swap_word, timing)) {
            LOG_INFO(Service, "nx2:vi2 present #{} queued swap interval {} at {} Hz",
                     m_presents, swap_interval, refresh_rate);
        }
        const auto now = system.CoreTiming().GetGlobalTimeNs();
        std::chrono::nanoseconds interval{};
        if (const u32 speed = PresentationSpeed(); speed != 0) {
            interval = std::chrono::nanoseconds{
                100'000'000'000LL * swap_interval / refresh_rate / speed};
        }
        m_release_time = interval.count() == 0 ? now : (std::max)(now, m_release_time);
        system.CoreTiming().ScheduleEvent(m_release_time, m_release_timer, true);
        m_release_time += interval;
        return {~m_release_syncpoint, 0, ++m_release_value, 0};
    }

    std::shared_ptr<Core::Timing::EventType> MakeReleaseTimer() {
        return Core::Timing::CreateEvent(
            std::string{Core::SaveState::ServiceBlobs::Nx2Vi2State::ReleaseEventName},
            [&syncpoints = system.Host1x().GetSyncpointManager(), id = m_release_syncpoint](
                s64, std::chrono::nanoseconds) -> std::optional<std::chrono::nanoseconds> {
                syncpoints.IncrementGuest(id);
                return std::nullopt;
            });
    }

    u32 m_release_syncpoint{~0U};
    u32 m_release_value{};
    std::chrono::nanoseconds m_release_time{};
    std::shared_ptr<Core::Timing::EventType> m_release_timer;

    u32 m_wait_timeouts{};
    struct PresentStats {
        long long frame_us{}, fence_us{}, composite_us{}, pace_us{}, max_fence_us{};
        long long max_frame_us{}, hitches{};
        u32 presents{}, ran_ahead{};
        u32 release_backstops{};
        std::chrono::steady_clock::time_point last_present{};
    } m_stats{};
    VideoCommon::Nx2Timeline::FrameStats m_timeline;
    u32 m_previous_fence_id{~0U};
    u32 m_previous_fence_value{};

    std::chrono::steady_clock::time_point m_next_vblank{};
    std::chrono::nanoseconds m_next_core_vblank{};
    std::atomic<bool> m_rebase_vblank{};
    u32 m_swap_word{};
    Nx2OotTime::FrameDelta m_oot_frame_delta;
    Nx2FrameInterval::Driver m_frame_interval_driver;

    u32 SwapInterval(u32 timing) {
        static const u32 forced_interval = [] {
            const char* value = std::getenv("EDEN_NX2_SWAP_INTERVAL");
            return value ? static_cast<u32>(std::strtoul(value, nullptr, 10)) : 0U;
        }();
        const auto* const process = system.ApplicationProcess();
        const bool mkw_dynamic =
            process != nullptr && process->GetProgramId() == Settings::MarioKartWorldProgramId &&
            process->IsMkwDynamicFpsPatchApplied() && Settings::values.mkw_dynamic_fps.GetValue();
        u32 swap_interval = std::clamp<u32>(timing >> 16, 1, 4);
        if (mkw_dynamic) {
            swap_interval = 1;
        }
        if (forced_interval != 0 && !system.GPU().IsNx2VideoPlaying()) {
            swap_interval = forced_interval;
        }
        return swap_interval;
    }

    u32 PresentationSpeed() const {
        const u32 speed = Settings::values.use_speed_limit.GetValue() ? Settings::SpeedLimit() : 0;
        return m_objects->mkw_movie_activity.PresentationSpeed(MkwMovieNow(system), speed);
    }

    bool PresentCoreClock() const {
        static constexpr bool enabled = true;
        return enabled && (kernel.IsMulticore() || Core::Det::ModeActive());
    }

    void PaceToVblank(u32 timing) {
        const u32 speed = PresentationSpeed();
        if (speed == 0) {
            return;
        }
        const u32 swap_interval = SwapInterval(timing);
        const u32 refresh_rate = (timing & 0xffff) >= 30 && (timing & 0xffff) <= 240 ? timing & 0xffff : 60;
        if (timing != std::exchange(m_swap_word, timing)) {
            LOG_INFO(Service, "nx2:vi2 present #{} swap interval {} at {} Hz (word 12 = {:#x})",
                     m_presents, swap_interval, refresh_rate, timing);
        }
        const auto interval = std::chrono::nanoseconds{
            100'000'000'000LL * swap_interval / refresh_rate / speed};
        if (PresentCoreClock()) {
            const auto now = system.CoreTiming().GetGlobalTimeNs();
            auto core_interval = interval;
            std::chrono::nanoseconds phase{}, period{};
            {
                std::scoped_lock lk{m_vsync->mutex};
                if (m_rebase_vblank.exchange(false)) {
                    if (m_vsync->period.count() > 0 && m_vsync->phase > now) {
                        m_vsync->phase -=
                            m_vsync->period * ((m_vsync->phase - now) / m_vsync->period + 1);
                    }
                }
                if (!m_vsync->events.empty()) {
                    phase = m_vsync->phase;
                    period = m_vsync->period;
                }
            }
            const bool shared_vsync = period.count() > 0 && speed == 100 &&
                                      period.count() == 1'000'000'000LL / refresh_rate;
            if (shared_vsync) {
                core_interval = period * swap_interval;
                if (m_next_core_vblank == std::chrono::nanoseconds{} ||
                    (m_next_core_vblank - phase).count() % period.count() != 0 ||
                    now > m_next_core_vblank + core_interval) {
                    m_next_core_vblank = now < phase ? phase - period
                                                    : phase + period * ((now - phase) / period);
                }
            } else if (m_next_core_vblank == std::chrono::nanoseconds{} ||
                       now > m_next_core_vblank + core_interval) {
                m_next_core_vblank = now;
            }
            if (now < m_next_core_vblank) {
                static_cast<void>(Kernel::GetCurrentThread(kernel).Sleep(
                    kernel, m_next_core_vblank.count() + 2));
            }
            m_next_core_vblank += core_interval;
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now > m_next_vblank + interval) {
            m_next_vblank = now;
        } else if (now < m_next_vblank) {
            const auto wait = std::chrono::duration_cast<std::chrono::nanoseconds>(m_next_vblank - now);
            static_cast<void>(Kernel::GetCurrentThread(kernel).Sleep(
                kernel, kernel.HardwareTimer().GetTick() + wait.count() + 2));
        }
        m_next_vblank += interval;
    }

    void WaitForBackThread() {
        struct Wake {
            std::mutex mutex;
            std::condition_variable cv;
            bool done{};
        };
        auto wake = std::make_shared<Wake>();
        VideoCommon::Nx2GpuLatency::NoteGuestWait();
        system.GPU().RunInOrder([wake] {
            {
                std::scoped_lock lk{wake->mutex};
                wake->done = true;
            }
            wake->cv.notify_all();
        });
        Core::Det::GpuWaitPoint(system, "nx2-back-thread");
        std::unique_lock lk{wake->mutex};
        wake->cv.wait_for(lk, std::chrono::milliseconds{4000},
                          [&] { return wake->done || !system.IsPoweredOn(); });
    }

    bool WaitForFrame(u32 fence_id, u32 fence_value, bool unless_gpu_waits = false) {
        if (fence_id >= 192) {
            return true;
        }
        auto& syncpoints = system.Host1x().GetSyncpointManager();
        if (Core::Det::GpuGateArmed() && Core::Det::OnCpuThread()) {
            return WaitForFrameDeterministic(fence_id, fence_value, unless_gpu_waits);
        }
        const auto start = std::chrono::steady_clock::now();
        auto deadline = start + std::chrono::milliseconds{unless_gpu_waits ? 4000 : 15000};
        if (!syncpoints.IsReadyGuest(fence_id, fence_value)) {
            VideoCommon::Nx2GpuLatency::NoteGuestWait();
            if (unless_gpu_waits && system.GPU().HasSuspendedChannels() &&
                !Settings::IsGPULevelHigh() && Settings::IsGPUFenceBehaviorDefault()) {
                const auto* const process = system.ApplicationProcess();
                if (process != nullptr && process->IsMkwDynamicFpsPatchApplied() &&
                    !Core::NvnHle::HleRunning()) {
                    return false;
                }
            }
            bool gpu_waited = false;
            bool gave_up = false;
            u32 last_syncpoint = syncpoints.GetGuestSyncpointValue(fence_id);
            const auto abort = [&] {
                if (!system.IsPoweredOn()) {
                    return true;
                }
                if (unless_gpu_waits) {
                    gpu_waited |= system.GPU().HasSuspendedChannels();
                    if (gpu_waited &&
                        std::chrono::steady_clock::now() - start > std::chrono::milliseconds{3}) {
                        gave_up = true;
                        return true;
                    }
                } else {
                    const u32 current_syncpoint = syncpoints.GetGuestSyncpointValue(fence_id);
                    if (current_syncpoint != last_syncpoint) {
                        last_syncpoint = current_syncpoint;
                        deadline = (std::max)(deadline,
                                              std::chrono::steady_clock::now() +
                                                  std::chrono::milliseconds{4000});
                    }
                }
                return false;
            };
            const auto poll = std::chrono::milliseconds{unless_gpu_waits ? 1 : 50};
            if (GuestFenceWait()) {
                WaitForFrameInGuest(fence_id, fence_value, deadline, abort, poll);
            }
            if (!gave_up && !syncpoints.IsReadyGuest(fence_id, fence_value) &&
                system.IsPoweredOn() && std::chrono::steady_clock::now() < deadline) {
                struct Wake {
                    std::mutex mutex;
                    std::condition_variable cv;
                    bool done{};
                };
                auto wake = std::make_shared<Wake>();
                syncpoints.RegisterGuestAction(fence_id, fence_value, [wake] {
                    {
                        std::scoped_lock lk{wake->mutex};
                        wake->done = true;
                    }
                    wake->cv.notify_all();
                });
                std::unique_lock lk{wake->mutex};
                while (!wake->done && !abort() && std::chrono::steady_clock::now() < deadline) {
                    wake->cv.wait_for(lk, poll);
                }
            }
            if (gave_up) {
                return false;
            }
        }
        if (unless_gpu_waits && !syncpoints.IsReadyGuest(fence_id, fence_value)) {
            return false;
        }
        if (!syncpoints.IsReadyGuest(fence_id, fence_value) && system.IsPoweredOn() &&
            m_wait_timeouts++ < 64) {
            LOG_WARNING(Service, "nx2:vi2 present #{} fence ({}, {}) not reached in time (now {})",
                        m_presents, fence_id, fence_value, syncpoints.GetGuestSyncpointValue(fence_id));
        }
        if (m_presents <= 8 || (m_presents % 600) == 0) {
            LOG_INFO(Service, "nx2:vi2 present #{} fence ({}, {}) now {}, waited {} us",
                     m_presents, fence_id, fence_value, syncpoints.GetGuestSyncpointValue(fence_id),
                     std::chrono::duration_cast<std::chrono::microseconds>(
                         std::chrono::steady_clock::now() - start)
                         .count());
        }
        return syncpoints.IsReadyGuest(fence_id, fence_value);
    }

    bool WaitForFrameDeterministic(u32 fence_id, u32 fence_value, bool unless_gpu_waits) {
        auto& syncpoints = system.Host1x().GetSyncpointManager();
        Core::Det::GpuWindow(system, "nx2-present");
        if (syncpoints.IsReadyGuest(fence_id, fence_value)) {
            return true;
        }
        if (unless_gpu_waits && system.GPU().HasSuspendedChannels()) {
            return false;
        }
        constexpr u32 MaxSlices = 15000;
        u32 slices = 0;
        const auto abort = [&] {
            return !system.IsPoweredOn() ||
                   (unless_gpu_waits && system.GPU().HasSuspendedChannels()) ||
                   ++slices > MaxSlices;
        };
        WaitForFrameInGuest(fence_id, fence_value, std::chrono::steady_clock::time_point::max(),
                            abort, std::chrono::milliseconds{1}, unless_gpu_waits);
        return syncpoints.IsReadyGuest(fence_id, fence_value);
    }

    static bool GuestFenceWait() {
        static const bool guest = [] {
            const char* value = std::getenv("EDEN_NX2_FENCE_WAIT");
            return value == nullptr || std::string_view{value} != "host";
        }();
        return guest;
    }

    struct FrameFenceWaiter {
        std::mutex mutex;
        bool alive{true};
        Kernel::KEvent* event{};
        u32 armed_id{~0U};
        u32 armed_value{};
    };
    std::shared_ptr<FrameFenceWaiter> m_frame_waiter = std::make_shared<FrameFenceWaiter>();
    bool m_host_while_suspended{true};

    template <typename Abort>
    void WaitForFrameInGuest(u32 fence_id, u32 fence_value,
                             const std::chrono::steady_clock::time_point& deadline, Abort& abort,
                             std::chrono::nanoseconds poll, bool exit_on_suspended = true) {
        auto& syncpoints = system.Host1x().GetSyncpointManager();
        auto& waiter = *m_frame_waiter;
        if (waiter.event == nullptr) {
            waiter.event = m_context.CreateEvent("nx2:vi2:FrameFence");
            m_events.push_back(waiter.event);
        }
        auto* const event = waiter.event;
        event->Clear(kernel);
        if (waiter.armed_id != fence_id || waiter.armed_value != fence_value) {
            waiter.armed_id = fence_id;
            waiter.armed_value = fence_value;
            syncpoints.RegisterGuestAction(fence_id, fence_value,
                                           [shared = m_frame_waiter, &kernel_ref = kernel] {
                                               std::scoped_lock lk{shared->mutex};
                                               if (shared->alive && shared->event != nullptr) {
                                                   shared->event->Signal(kernel_ref);
                                               }
                                           });
        }
        while (!syncpoints.IsReadyGuest(fence_id, fence_value)) {
            if (abort() || (exit_on_suspended && m_host_while_suspended &&
                            system.GPU().HasSuspendedChannels())) {
                return;
            }
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                return;
            }
            const auto slice = (std::min)(
                poll, std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - now));
            s32 index{};
            Kernel::KSynchronizationObject* object = &event->GetReadableEvent();
            const Result result = Kernel::KSynchronizationObject::Wait(
                kernel, &index, &object, 1, kernel.HardwareTimer().GetTick() + slice.count());
            if (result == Kernel::ResultTerminationRequested) {
                return;
            }
            event->Clear(kernel);
        }
    }

    void Composite(u32 image_id, u32 fence_id, u32 fence_value, u32 shown_size, u32 flags) {
        u64 address{};
        Nx2ImageLayout layout{};
        u32 image_format{};
        {
            std::scoped_lock lk{m_objects->mutex};
            const auto image = m_objects->images.find(image_id);
            if (image == m_objects->images.end()) {
                return;
            }
            const auto memory = m_objects->memories.find(image->second.memory);
            if (memory == m_objects->memories.end() || memory->second.address == 0) {
                return;
            }
            address = memory->second.address;
            layout = Nx2CalculateImageLayout(image->second.preference.data());
            image_format = image->second.preference[6];
        }
        const auto device = Nvidia::Devices::Nx2GpuMemoryRegistry::Get().DeviceAddressOf(address);
        if (!device) {
            LOG_WARNING(Service, "nx2:vi2 present: image {} at {:#x} has no device mapping",
                        image_id, address);
            return;
        }
        u32 crop_width = layout.width;
        u32 crop_height = layout.height;
        const u32 shown_width = (shown_size & 0xFFFF) + 1, shown_height = (shown_size >> 16) + 1;
        const bool has_shown_size = shown_size != 0 && shown_width <= layout.width &&
                                    shown_height <= layout.height;
        if (has_shown_size) {
            crop_width = shown_width;
            crop_height = shown_height;
        }
        if (!Settings::IsDockedMode()) {
            crop_width = (std::min)(crop_width, 1920U);
            crop_height = (std::min)(crop_height, 1080U);
        } else if (!has_shown_size &&
                   system.GetApplicationProcessProgramID() ==
                       Common::GameIds::MarioKartWorldProgramId &&
                   layout.width == 3840 && layout.height == 2160) {
            crop_width = 2560;
            crop_height = 1440;
        }
        static const u32 env_crop_w = [] {
            const char* v = std::getenv("EDEN_NX2_CROP_WIDTH");
            return v ? static_cast<u32>(std::strtoul(v, nullptr, 10)) : 0U;
        }();
        static const u32 env_crop_h = [] {
            const char* v = std::getenv("EDEN_NX2_CROP_HEIGHT");
            return v ? static_cast<u32>(std::strtoul(v, nullptr, 10)) : 0U;
        }();
        if (env_crop_w != 0 && env_crop_h != 0) {
            crop_width = env_crop_w;
            crop_height = env_crop_h;
        }
        const u64 shown = (u64{layout.width} << 48) | (u64{layout.height} << 32) |
                          (u64{crop_width} << 16) | crop_height;
        if (shown != m_shown_layout) {
            m_shown_layout = shown;
            LOG_INFO(Service,
                     "nx2:vi2 composite image {} layout {}x{}, drawn area {:#x}, crop {}x{}",
                     image_id, layout.width, layout.height, shown_size, crop_width, crop_height);
        }
        std::vector<Tegra::FramebufferConfig> layers{Tegra::FramebufferConfig{
            .address = *device,
            .offset = 0,
            .width = layout.width,
            .height = layout.height,
            .stride = static_cast<u32>(layout.pitch / 4),
            .pixel_format = image_format == 4 ? android::PixelFormat::Rgba1010102
                                              : android::PixelFormat::Rgba8888,
            .transform_flags = Nx2PresentTransform(flags),
            .crop_rect = {0, 0, static_cast<int>(crop_width), static_cast<int>(crop_height)},
            .blending = Tegra::BlendMode::Opaque,
            .native_tiling = true,
        }};
        std::vector<Nvidia::NvFence> fences;
        if (fence_id < 192) {
            fences.push_back({static_cast<s32>(fence_id), fence_value});
        }
        system.GPU().RequestComposite(std::move(layers), std::move(fences));
        CaptureFrame();
        DumpRanges();
        if (!PresentQueue()) {
            system.SpeedLimiter().DoSpeedLimiting(system.CoreTiming().GetGlobalTimeUs());
        }
        system.GetPerfStats().EndSystemFrame();
        system.GetPerfStats().BeginSystemFrame();
    }

    void CaptureFrame() {
        static const char* const directory = std::getenv("EDEN_NX2_FRAME_CAPTURE");
        if (m_capture_pending->load()) {
            return;
        }
        std::string path;
        if (VideoCommon::Nx2Diag::Active() && !VideoCommon::Nx2Diag::DrawListDir().empty()) {
            if (const auto id = VideoCommon::Nx2Diag::Diagnostics::Get().TakeScreenshotRequest()) {
                path = fmt::format("{}/capture-{}.tga", VideoCommon::Nx2Diag::DrawListDir().string(), *id);
            }
        }
        if (directory != nullptr && (m_presents % 30) == 0) {
            const auto burst = std::filesystem::path{directory} / "burst";
            if (std::FILE* file = std::fopen(burst.string().c_str(), "r")) {
                int count = 0;
                if (std::fscanf(file, "%d", &count) == 1 && count > 0) {
                    m_burst_left = static_cast<u32>(count);
                }
                std::fclose(file);
                std::error_code ec;
                std::filesystem::remove(burst, ec);
            }
        }
        if (path.empty() && directory != nullptr &&
            (m_burst_left > 0 || (Common::FrameCapture::Periodic() && (m_presents % 120) == 1) ||
             Common::FrameCapture::Listed(m_presents))) {
            path = fmt::format("{}/nx2-frame-{:05}.tga", directory, m_presents);
            if (m_burst_left > 0 && !m_capture_pending->load()) {
                m_burst_left--;
            }
        }
        static const bool flash_watch = std::getenv("EDEN_NX2_FLASH_WATCH") != nullptr;
        std::string watch_dir;
        if (flash_watch && directory != nullptr && m_burst_left == 0) {
            watch_dir = directory;
            path = watch_dir + "/flash-watch.tga";
            if (m_last_capture == nullptr) {
                m_last_capture = std::make_shared<std::vector<u8>>();
            }
        }
        if (path.empty() || m_capture_pending->exchange(true)) {
            return;
        }
        const auto layout = Layout::DefaultFrameLayout(1280, 720);
        auto pixels = std::make_shared<std::vector<u8>>(layout.width * layout.height * 4);
        auto pending = m_capture_pending;
        system.GPU().Renderer().RequestScreenshot(
            pixels->data(),
            [pixels, layout, path, watch_dir, present = m_presents, white_state = m_white_state,
             last_capture = m_last_capture, pending](bool invert_y) {
                std::array<u8, 18> header{};
                header[2] = 2;
                header[12] = static_cast<u8>(layout.width);
                header[13] = static_cast<u8>(layout.width >> 8);
                header[14] = static_cast<u8>(layout.height);
                header[15] = static_cast<u8>(layout.height >> 8);
                header[16] = 32;
                header[17] = invert_y ? 0x08 : 0x28;
                u32 white = 0;
                for (size_t i = 0; i + 3 < pixels->size(); i += 4) {
                    const u8* const p = pixels->data() + i;
                    white += std::min({p[0], p[1], p[2]}) > 245;
                }
                if (!watch_dir.empty()) {
                    const u32 median = white_state->Median();
                    const bool flash = white > 1500 && white > 2 * median + 200;
                    if (flash) {
                        LOG_INFO(Service,
                                 "nx2: flash watch: present {} has {} near-white pixels (median {})",
                                 present, white, median);
                        const auto saved = fmt::format("{}/flash-{:05}.tga", watch_dir, present);
                        if (std::FILE* file = std::fopen(saved.c_str(), "wb")) {
                            std::fwrite(header.data(), 1, header.size(), file);
                            std::fwrite(pixels->data(), 1, pixels->size(), file);
                            std::fclose(file);
                        }
                        if (last_capture != nullptr && last_capture->size() == pixels->size()) {
                            const auto before = fmt::format("{}/before-{:05}.tga", watch_dir, present);
                            if (std::FILE* file = std::fopen(before.c_str(), "wb")) {
                                std::fwrite(header.data(), 1, header.size(), file);
                                std::fwrite(last_capture->data(), 1, last_capture->size(), file);
                                std::fclose(file);
                            }
                        }
                    }
                    white_state->Push(white);
                    last_capture->assign(pixels->begin(), pixels->end());
                    pending->store(false);
                    return;
                }
                if (std::FILE* file = std::fopen(path.c_str(), "wb")) {
                    std::fwrite(header.data(), 1, header.size(), file);
                    std::fwrite(pixels->data(), 1, pixels->size(), file);
                    std::fclose(file);
                }
                pending->store(false);
            },
            layout);
    }

    void DumpRanges() {
        static const std::string spec = [] {
            const char* text = std::getenv("EDEN_NX2_DUMP");
            return text ? std::string{text} : std::string{};
        }();
        if (spec.empty() || m_presents != std::strtoull(spec.c_str(), nullptr, 10)) {
            return;
        }
        const char* const directory = std::getenv("EDEN_NX2_FRAME_CAPTURE");
        size_t position = spec.find(':');
        while (position != std::string::npos) {
            char* end{};
            const u64 address = std::strtoull(spec.c_str() + position + 1, &end, 16);
            const u64 size = *end == ':' ? std::strtoull(end + 1, &end, 16) : 0;
            position = spec.find(',', position + 1);
            const std::string path = fmt::format("{}/nx2-dump-{:x}.bin", directory ? directory : ".", address);
            static_cast<void>(system.GPU().RunOnGpuThread([&system = system, address, size, path] {
                std::vector<u8> bytes(size);
                for (u64 current = address; current < address + size;) {
                    const u64 chunk = std::min((current | 0xfff) + 1, address + size) - current;
                    if (const auto device = Nvidia::Devices::Nx2GpuMemoryRegistry::Get().DeviceAddressOf(current)) {
                        system.GPU().Renderer().ReadRasterizer()->FlushRegion(*device, chunk);
                        system.Host1x().MemoryManager().ReadBlock(*device, bytes.data() + (current - address), chunk);
                    }
                    current += chunk;
                }
                if (std::FILE* file = std::fopen(path.c_str(), "wb")) {
                    std::fwrite(bytes.data(), 1, bytes.size(), file);
                    std::fclose(file);
                }
                LOG_INFO(Service, "nx2: dumped {:#x} bytes at {:#x} to {}", size, address, path);
            }));
        }
    }

    void CancelClientBuffer(HLERequestContext& ctx) {
        constexpr u64 AvailableSlots = 0x7fff;
        TipcReplyWords(ctx, {static_cast<u32>(AvailableSlots),
                             static_cast<u32>(AvailableSlots >> 32), 0, 0, 0, 0});
    }

    void QueryDisplayRefreshRate(HLERequestContext& ctx) {
        TipcReplyWords(ctx, {60, 0});
    }

    void QueryDisplayHdrPaperWhite(HLERequestContext& ctx) {
        TipcReplyWords(ctx, {203});
    }

    void QueryDisplayHdrStatus(HLERequestContext& ctx) {
        TipcReplyWords(ctx, {1, 0, 400});
    }

    void GetLayerBufferBits(HLERequestContext& ctx) {
        constexpr u64 AvailableSlots = 0x7fff;
        TipcReplyWords(ctx, {static_cast<u32>(AvailableSlots), static_cast<u32>(AvailableSlots >> 32)});
    }

    void ReturnOne(HLERequestContext& ctx) {
        LOG_WARNING(Service, "(STUBBED) nx2:vi2 TIPC {}, returning 1", ctx.GetCommand());
        TipcReplyWords(ctx, {1});
    }

    void GetBufferMaxResolution(HLERequestContext& ctx) {
        const auto* packet = ctx.CommandBuffer();
        const u64 name = u64{packet[2]} | (u64{packet[3]} << 32);
        constexpr u64 DefaultDisplay = 0x00746c7561666564ULL;
        Result result = Kernel::ResultInvalidCombination;
        u64 mode{};
        if (packet[0] == 0x7a && packet[1] == 2) {
            result = Result{ErrorModule::VI, 7};
            if (name == DefaultDisplay) {
                static const char* forced = std::getenv("EDEN_VI2_MAX_RESOLUTION_MODE");
                mode = forced ? std::strtoull(forced, nullptr, 0) : Settings::IsDockedMode() ? 4 : 2;
                result = ResultSuccess;
            }
        }
        IPC::ResponseBuilder rb{ctx, 4};
        rb.Push(result.raw);
        rb.Push(mode);
    }

    void GetTimestampRecorderCount(HLERequestContext& ctx) {
        LOG_WARNING(Service, "(STUBBED) nx2:vi2 TIPC 5, returning 7");
        TipcReplyWords(ctx, {7});
    }

    void ReturnEvent(HLERequestContext& ctx) {
        LOG_WARNING(Service, "(STUBBED) nx2:vi2 TIPC {} [2]={:#x} [3]={:#x}, returning an event",
                    ctx.GetCommand(), ctx.CommandBuffer()[2], ctx.CommandBuffer()[3]);
        auto* event = m_context.CreateEvent(fmt::format("nx2:vi2:Event{}", m_events.size()));
        m_events.push_back(event);
        IPC::ResponseBuilder rb{ctx, 2, 1, 0};
        rb.Push(ResultSuccess);
        rb.PushCopyObjects(ctx, event->GetReadableEvent());
    }

    void AcquireNativeEvent(HLERequestContext& ctx) {
        const u32 index = ctx.CommandBuffer()[2];
        if (index >= m_native_events.size()) {
            LOG_ERROR(Service, "nx2:vi2 31 index {} out of range", index);
            IPC::ResponseBuilder rb{ctx, 2};
            rb.Push(ResultUnknown);
            return;
        }
        LOG_INFO(Service, "nx2:vi2 31 native event {}", index);
        ReplyNativeEvent(ctx, index);
    }

    void DuplicateNativeEvent(HLERequestContext& ctx) {
        const u32* words = ctx.CommandBuffer();
        u32 data = 2;
        if (words[1] >> 31) {
            const u32 descriptor = words[2];
            data = 3 + ((descriptor >> 1) & 0xf) + ((descriptor >> 5) & 0xf) + (descriptor & 1 ? 2 : 0);
        }
        const u32 index = words[data];
        if (index >= m_native_events.size()) {
            LOG_ERROR(Service, "nx2:vi2 32 index {} out of range", index);
            IPC::ResponseBuilder rb{ctx, 2};
            rb.Push(ResultUnknown);
            return;
        }
        LOG_INFO(Service, "nx2:vi2 32 native event {}", index);
        ReplyNativeEvent(ctx, index);
    }

    void BindVsync(HLERequestContext& ctx) {
        const u32 index = ctx.CommandBuffer()[4];
        LOG_INFO(Service, "nx2:vi2 261 native event {} -> vsync", index);
        if (index < m_native_events.size() && m_native_events[index]) {
            SetVsyncSlot(index, true);
        }
        TipcReplyWords(ctx, {});
    }

    void BindChange(HLERequestContext& ctx) {
        const u32 index = ctx.CommandBuffer()[4];
        LOG_INFO(Service, "nx2:vi2 {} native event {} -> change notification", ctx.GetCommand(), index);
        if (index < m_native_events.size() && m_native_events[index]) {
            SetVsyncSlot(index, false);
            m_native_events[index]->Signal(system.Kernel());
        }
        TipcReplyWords(ctx, {});
    }

    void UnbindNativeEvent(HLERequestContext& ctx) {
        const u32 index = ctx.CommandBuffer()[4];
        LOG_INFO(Service, "nx2:vi2 {} native event {} unbound", ctx.GetCommand(), index);
        if (index < m_native_events.size() && m_native_events[index]) {
            SetVsyncSlot(index, false);
        }
        TipcReplyWords(ctx, {});
    }

    void ReplyNativeEvent(HLERequestContext& ctx, u32 index) {
        auto*& event = m_native_events[index];
        if (!event) {
            event = m_context.CreateEvent(fmt::format("nx2:vi2:Native{}", index));
            m_events.push_back(event);
            SetVsyncSlot(index, true);
            StartVsyncTimer();
        }
        IPC::ResponseBuilder rb{ctx, 2, 1, 0};
        rb.Push(ResultSuccess);
        rb.PushCopyObjects(ctx, event->GetReadableEvent());
    }

    void SetVsyncSlot(u32 index, bool on) {
        auto* event = m_native_events[index];
        std::scoped_lock lk{m_vsync->mutex};
        auto& list = m_vsync->events;
        const auto it = std::find(list.begin(), list.end(), event);
        if (on && it == list.end()) {
            list.push_back(event);
        } else if (!on && it != list.end()) {
            list.erase(it);
        }
    }

    void StartVsyncTimer() {
        if (!m_vsync_timer) {
            static constexpr std::chrono::nanoseconds VblankInterval{1'000'000'000LL / 60};
            const bool core_clock = PresentCoreClock();
            std::chrono::nanoseconds first_vblank{};
            if (core_clock) {
                first_vblank = system.CoreTiming().GetGlobalTimeNs() + VblankInterval;
                std::scoped_lock lk{m_vsync->mutex};
                m_vsync->phase = first_vblank;
                m_vsync->period = VblankInterval;
            }
            m_vsync_timer = Core::Timing::CreateEvent(
                "nx2:vi2 vsync",
                [vsync_state = m_vsync, &kernel = system.Kernel(), core_clock](
                    s64 scheduled, std::chrono::nanoseconds) -> std::optional<std::chrono::nanoseconds> {
                    std::scoped_lock lk{vsync_state->mutex};
                    if (core_clock) {
                        vsync_state->phase = std::chrono::nanoseconds{scheduled};
                    }
                    for (auto* vsync : vsync_state->events) {
                        vsync->Signal(kernel);
                    }
                    return std::nullopt;
                });
            if (core_clock) {
                system.CoreTiming().ScheduleLoopingEvent(first_vblank, VblankInterval, m_vsync_timer,
                                                        true);
            } else {
                system.CoreTiming().ScheduleLoopingEvent(VblankInterval, VblankInterval, m_vsync_timer);
            }
        }
    }

    KernelHelpers::ServiceContext m_context;
    std::shared_ptr<Nx2NativeObjects> m_objects;
    std::vector<Kernel::KEvent*> m_events;
    std::array<Kernel::KEvent*, 8> m_native_events{};
    struct VsyncState {
        std::mutex mutex;
        std::vector<Kernel::KEvent*> events;
        std::chrono::nanoseconds phase{}, period{};
    };
    std::shared_ptr<VsyncState> m_vsync = std::make_shared<VsyncState>();
    std::shared_ptr<Core::Timing::EventType> m_vsync_timer;
    u64 m_presents{};
    u64 m_shown_layout{};
    std::shared_ptr<std::atomic<bool>> m_capture_pending = std::make_shared<std::atomic<bool>>(false);
    u32 m_burst_left{};
    struct WhiteHistory {
        std::array<u32, 16> counts{};
        size_t next{};
        u32 last{};
        void Push(u32 white) {
            std::swap(counts[next], last);
            next = (next + 1) % counts.size();
        }
        u32 Median() const {
            std::array<u32, 16> sorted = counts;
            std::sort(sorted.begin(), sorted.end());
            return sorted[sorted.size() / 2];
        }
    };
    std::shared_ptr<WhiteHistory> m_white_state = std::make_shared<WhiteHistory>();
    std::shared_ptr<std::vector<u8>> m_last_capture;
};

inline bool Nx2FirstVideoCommand(std::string_view service, u32 command) {
    static std::mutex mutex;
    static std::set<std::pair<std::string, u32>> seen;
    std::scoped_lock lk{mutex};
    return seen.emplace(std::string{service}, command).second;
}

class INx2VideoSession final : public ServiceFramework<INx2VideoSession> {
public:
    explicit INx2VideoSession(Core::System& system_, std::shared_ptr<Nx2NativeObjects> objects_,
                              const char* name)
        : ServiceFramework{system_, name}, m_context{system_, name},
          m_objects{std::move(objects_)} {
        m_release_wake->owner = this;
        RegisterHandlersTipc({
            {1, &INx2VideoSession::CreateDecoderService, "CreateVideoDecoderSession"},
            {3, &INx2VideoSession::GetEvent, "GetInputEvent"},
            {6, &INx2VideoSession::Start, "Start"},
            {8, &INx2VideoSession::Flush, "Flush"},
            {101, &INx2VideoSession::Configure, "Configure"},
            {109, &INx2VideoSession::SubmitInput, "Decode"},
            {115, &INx2VideoSession::Finalize, "FinalizeVideoDecoder"},
            {200, &INx2VideoSession::Succeed, "InitializeVideoDecoderWithTransferMemory"},
            {201, &INx2VideoSession::Succeed, "InitializeWithFlag"},
            {202, &INx2VideoSession::Succeed, "InitializeWithFlagAndValue"},
            {207, &INx2VideoSession::Flush, "Stop"},
            {210, &INx2VideoSession::Succeed, "InitializeVideoDecoderWithRemoteMemory"},
            {212, &INx2VideoSession::UnregisterBuffer, "UnbindFrame"},
            {213, &INx2VideoSession::GetOutputInfo, "GetFrame"},
            {311, &INx2VideoSession::RegisterBuffer, "BindFrame"},
            {314, &INx2VideoSession::ReleaseBuffer, "DestroyFrame"},
            {400, &INx2VideoSession::SubmitInput, "Decode2"},
        });
    }

    bool CaptureSaveState(SaveStateBlob& out) override {
        if (!m_worker.joinable() && m_ready_timer == nullptr && m_syncpoint == NoSyncpoint) {
            return false;
        }
        Core::SaveState::ServiceBlobs::Nx2VideoState state{};
        state.stopped = m_ready->IsRunning() ? 0 : 1;
        size_t decoded_lost = 0;
        {
            std::unique_lock lk{m_mutex};
            if (m_worker.joinable() && !m_codec.empty() &&
                !Tegra::Host1x::CanDetectVideoKeyframe(m_codec)) {
                out.refusal = fmt::format("{}: codec \"{}\" cannot restart at a keyframe",
                                          GetServiceName(), m_codec);
                return false;
            }
            if (m_worker.joinable() &&
                !m_idle_cv.wait_for(lk, std::chrono::milliseconds{500}, [&] { return m_idle; })) {
                out.refusal = fmt::format("{}: the video decoder thread didn't get idle",
                                          GetServiceName());
                return false;
            }
            state.codec = m_codec;
            state.width = m_width;
            state.height = m_height;
            state.movie_program_id = m_movie_program_id;
            state.configured = m_worker.joinable() ? 1 : 0;
            state.stream_ended = m_stream_ended ? 1 : 0;
            state.submitted = m_submitted;
            state.syncpoint = m_syncpoint;
            state.sync_base = m_sync_base;
            state.handed = m_handed;
            if (m_syncpoint != NoSyncpoint) {
                state.syncpoint_value =
                    system.Host1x().GetSyncpointManager().GetGuestSyncpointValue(m_syncpoint);
            }
            state.pending_ends = static_cast<u32>(m_inputs.PendingEndsForSaveState());
            state.frames_out = m_frames_out;
            state.frames_dropped = m_frames_dropped;
            state.frame_interval = m_frame_interval;
            state.last_decoded_pts = m_last_decoded_pts;
            for (const auto& in : m_inputs.PacketsForSaveState()) {
                state.inputs.push_back({in.data, in.pts, static_cast<u8>(in.end ? 1 : 0)});
            }
            if (const auto& refused = m_inputs.RefusedForSaveState()) {
                state.has_refused = 1;
                state.refused = {refused->data, refused->pts, static_cast<u8>(refused->end ? 1 : 0)};
            }
            state.free_images.assign(m_free.begin(), m_free.end());
            state.completed_free.assign(m_completed_free.begin(), m_completed_free.end());
            state.parameter_sets = m_parameter_sets;
            state.registered.assign(m_registered.begin(), m_registered.end());
            for (const auto& [image, fence] : m_release_fences) {
                state.release_fences.push_back({image, fence.syncpoint, fence.value});
            }
            for (const auto& o : m_outputs) {
                state.outputs.push_back({o.image, o.width, o.height, o.end ? 1U : 0U, o.pts});
            }
            if (std::any_of(m_decoded.begin(), m_decoded.end(),
                            [](const Decoded& frame) { return frame.end; })) {
                out.refusal = fmt::format("{}: the end of the stream was already decoded but not "
                                          "yet delivered",
                                          GetServiceName());
                return false;
            }
            decoded_lost = m_decoded.size();
        }
        auto ar = Common::SaveState::Archive::ForWrite();
        if (!state.Serialize(ar)) {
            out.refusal = ar.Error();
            return false;
        }
        out.kind = Core::SaveState::ServiceBlobs::KindNx2Video;
        out.data = ar.TakeBuffer();
        LOG_INFO(Service,
                 "{} save state: codec \"{}\" {}x{}, {} inputs queued, {} images free, {} finished, "
                 "{} handed on syncpoint {}, {} decoded frames not kept",
                 GetServiceName(), state.codec, state.width, state.height, state.inputs.size(),
                 state.free_images.size(), state.outputs.size(), state.handed, state.syncpoint,
                 decoded_lost);
        return true;
    }

    bool HoldForSaveState(std::string& why) override {
        std::unique_lock lk{m_mutex};
        m_save_hold = true;
        if (m_worker.joinable() &&
            !m_idle_cv.wait_for(lk, std::chrono::seconds{2}, [&] { return m_idle; })) {
            m_save_hold = false;
            lk.unlock();
            m_cv.notify_all();
            why = "the video decoder thread didn't stop";
            return false;
        }
        return true;
    }

    bool CanRestoreSaveStateSameBoot(const SaveStateBlob& blob, std::string& why) override {
        if (blob.kind != Core::SaveState::ServiceBlobs::KindNx2Video) {
            return true;
        }
        Core::SaveState::ServiceBlobs::Nx2VideoState state{};
        auto ar = Common::SaveState::Archive::ForRead(blob.data);
        if (!state.Serialize(ar) || ar.Remaining() != 0) {
            why = "the saved video decoder state is damaged";
            return false;
        }
        if (!state.codec.empty() && !Tegra::Host1x::CanDetectVideoKeyframe(state.codec)) {
            why = fmt::format("codec \"{}\" cannot restart at a keyframe", state.codec);
            return false;
        }
        return true;
    }

    void ReleaseSaveStateHold() override {
        {
            std::scoped_lock lk{m_mutex};
            m_save_hold = false;
        }
        m_cv.notify_all();
    }

    SameBootPolicy SaveStateSameBootPolicy() const override {
        return SameBootPolicy::Restore;
    }

    bool RestoreSaveStateSameBoot(const SaveStateBlob& blob) override {
        StopWorker();
        if (blob.kind == Core::SaveState::ServiceBlobs::KindNx2Video) {
            Core::SaveState::ServiceBlobs::Nx2VideoState state{};
            auto ar = Common::SaveState::Archive::ForRead(blob.data);
            if (state.Serialize(ar) && state.version >= 2 && state.syncpoint != NoSyncpoint &&
                state.syncpoint == m_syncpoint && state.syncpoint < HostSyncpoints) {
                auto& syncpoints = system.Host1x().GetSyncpointManager();
                const u32 live = syncpoints.GetGuestSyncpointValue(state.syncpoint);
                if (live != state.syncpoint_value) {
                    syncpoints.SetGuestValueForSaveState(state.syncpoint, state.syncpoint_value);
                    LOG_INFO(Service, "{} save state: syncpoint {} put back from {} to {}",
                             GetServiceName(), state.syncpoint, live, state.syncpoint_value);
                }
            }
        }
        {
            std::scoped_lock lk{m_mutex};
            m_inputs.Clear();
            m_decoded.clear();
            m_free.clear();
            m_completed_free.clear();
            m_registered.clear();
            m_release_fences.clear();
            m_outputs.clear();
            m_flush = false;
            m_quit = false;
        }
        return RestoreSaveState(blob);
    }

    bool RestoreSaveState(const SaveStateBlob& blob) override {
        if (blob.kind != Core::SaveState::ServiceBlobs::KindNx2Video || m_worker.joinable()) {
            return false;
        }
        Core::SaveState::ServiceBlobs::Nx2VideoState state{};
        auto ar = Common::SaveState::Archive::ForRead(blob.data);
        if (!state.Serialize(ar) || ar.Remaining() != 0) {
            return false;
        }
        if (!state.codec.empty() && !Tegra::Host1x::CanDetectVideoKeyframe(state.codec)) {
            LOG_ERROR(Service, "{} save state: codec \"{}\" cannot restart at a keyframe",
                      GetServiceName(), state.codec);
            return false;
        }
        if (state.syncpoint != NoSyncpoint && !NvdrvSyncpoints().IsSyncpointAllocated(state.syncpoint)) {
            LOG_ERROR(Service, "{} save state: syncpoint {} is not allocated", GetServiceName(),
                      state.syncpoint);
            return false;
        }
        {
            std::scoped_lock lk{m_mutex};
            m_codec = state.codec;
            m_width = state.width;
            m_height = state.height;
            m_movie_program_id = state.movie_program_id;
            m_stream_ended = state.stream_ended != 0;
            m_submitted = state.submitted;
            m_syncpoint = state.syncpoint;
            m_sync_base = state.sync_base;
            m_handed = state.handed;
            m_frames_out = state.frames_out;
            m_frames_dropped = state.frames_dropped;
            m_frame_interval = state.frame_interval;
            m_last_decoded_pts = state.last_decoded_pts;
            std::deque<Input> inputs;
            for (auto& in : state.inputs) {
                inputs.push_back({std::move(in.data), in.pts, in.end != 0});
            }
            std::optional<Input> refused;
            if (state.has_refused != 0) {
                refused = Input{std::move(state.refused.data), state.refused.pts,
                                state.refused.end != 0};
            }
            m_inputs.RestoreForSaveState(std::move(inputs), std::move(refused), state.pending_ends);
            m_free.assign(state.free_images.begin(), state.free_images.end());
            m_completed_free.clear();
            for (const u32 image : state.completed_free) {
                if (std::find(m_free.begin(), m_free.end(), image) != m_free.end()) {
                    m_completed_free.insert(image);
                }
            }
            m_writing = false;
            m_writing_completed = false;
            m_parameter_sets = std::move(state.parameter_sets);
            m_registered = std::set<u32>(state.registered.begin(), state.registered.end());
            m_release_fences.clear();
            for (const auto& f : state.release_fences) {
                m_release_fences[f.image] = Fence{f.syncpoint, f.value};
            }
            m_outputs.clear();
            for (const auto& o : state.outputs) {
                m_outputs.push_back({o.image, o.width, o.height, o.pts, o.end != 0});
            }
            m_decoded.clear();
            m_clock.Reset();
            m_dropped_in_a_row = 0;
            m_wait_keyframe = true;
            m_keyframe_drops = 0;
            m_ready->room.store(!m_stream_ended && m_inputs.HasRoom(), std::memory_order_relaxed);
        }
        m_ready->SetRunning(system.Kernel(), state.stopped == 0);
        if (state.configured != 0) {
            std::scoped_lock lk{m_mutex};
            m_pending_worker_start = true;
        }
        LOG_INFO(Service,
                 "{} save state restored: codec \"{}\" {}x{}, {} inputs, {} images free, {} "
                 "finished, {} handed on syncpoint {}; decoding restarts at the next keyframe",
                 GetServiceName(), state.codec, state.width, state.height, state.inputs.size(),
                 state.free_images.size(), state.outputs.size(), state.handed, state.syncpoint);
        return true;
    }

    void FinishSaveStateRestore() override {
        bool start = false;
        {
            std::scoped_lock lk{m_mutex};
            start = m_pending_worker_start && !m_quit && !m_worker.joinable();
        }
        if (start) {
            m_worker = std::thread{[this] { DecodeLoop(); }};
            std::scoped_lock lk{m_mutex};
            m_pending_worker_start = false;
        }
    }

    void StopWorker() {
        {
            std::scoped_lock lk{m_mutex};
            m_pending_worker_start = false;
        }
        if (m_worker.joinable()) {
            {
                std::scoped_lock lk{m_mutex};
                m_quit = true;
            }
            m_cv.notify_all();
            m_worker.join();
        }
    }

    ~INx2VideoSession() override {
        m_ready->SetRunning(system.Kernel(), false);
        {
            std::unique_lock lk{m_release_wake->mutex};
            m_release_wake->alive = false;
            m_release_wake->owner = nullptr;
            m_release_wake->drained_cv.wait(lk, [this] {
                return m_release_wake->active_drains == 0;
            });
        }
        StopWorker();
        if (m_movie_program_id == Common::GameIds::MarioKartWorldProgramId && m_width >= 1920) {
            m_objects->mkw_movie_activity.Reset();
        }
        {
            std::scoped_lock lk{m_ready->mutex};
            m_ready->event = nullptr;
        }
        if (m_ready_timer) {
            system.CoreTiming().UnscheduleEvent(m_ready_timer);
        }
        if (m_event != nullptr) {
            m_context.CloseEvent(m_event);
        }
        if (m_syncpoint != NoSyncpoint) {
            NvdrvSyncpoints().FreeSyncpoint(m_syncpoint);
        }
    }

private:
    using Input = Nx2VideoInputQueue::Input;
    struct Decoded {
        std::optional<Tegra::Host1x::Nx2Picture> picture;
        u64 pts;
        bool end;
    };
    struct Output {
        u32 image;
        u32 width;
        u32 height;
        u64 pts;
        bool end;
    };
    struct Fence {
        u32 syncpoint;
        u32 value;
    };

    static constexpr u32 NoSyncpoint = ~0U;
    static constexpr size_t MaxDecodedAhead = 2;
    static constexpr u32 HostSyncpoints = 192;
    static constexpr u32 MaxDroppedInARow = 30;
    static constexpr size_t MaxHeldForPacing = 2;

    void Log(HLERequestContext& ctx, std::string_view what) {
        const auto* w = ctx.CommandBuffer();
        if (Nx2FirstVideoCommand(GetServiceName(), ctx.GetCommand())) {
            LOG_INFO(Service, "{} TIPC {} {} (first use): words {:08x}", GetServiceName(),
                     ctx.GetCommand(), what, fmt::join(std::span<const u32>{w, 12}, " "));
        } else if (static const bool trace = std::getenv("EDEN_NX2_VDEC_TRACE") != nullptr; trace) {
            LOG_INFO(Service, "{} TIPC {} {}: [2]={:#x} [3]={:#x} [4]={:#x} [5]={:#x}",
                     GetServiceName(), ctx.GetCommand(), what, w[2], w[3], w[4], w[5]);
        } else {
            LOG_DEBUG(Service, "{} TIPC {} {}: [2]={:#x} [3]={:#x} [4]={:#x} [5]={:#x}",
                      GetServiceName(), ctx.GetCommand(), what, w[2], w[3], w[4], w[5]);
        }
    }

    Nvidia::NvCore::SyncpointManager& NvdrvSyncpoints() {
        return system.ServiceManager()
            .GetService<Nvidia::NVDRV>("nvdrv", true)
            ->GetModule()
            ->GetContainer()
            .GetSyncpointManager();
    }

    void CreateDecoderService(HLERequestContext& ctx) {
        ctx.GetManager()->GetServerManager().StartAdditionalHostThreads("am:video", 2);
        Log(ctx, "create decoder service");
        ReturnRawSession(system, ctx,
                         std::make_shared<INx2VideoSession>(system, m_objects, "nx2:vdecsvc"));
    }

    void Succeed(HLERequestContext& ctx) {
        Log(ctx, "");
        TipcReplyWords(ctx, {});
    }

    void Start(HLERequestContext& ctx) {
        Log(ctx, "start");
        m_ready->SetRunning(system.Kernel(), true);
        m_ready->Signal(system.Kernel());
        TipcReplyWords(ctx, {});
    }

    void Configure(HLERequestContext& ctx) {
        const auto* w = ctx.CommandBuffer();
        std::string codec;
        std::span<const u8> name_buf;
        if (!ctx.BufferDescriptorA().empty()) {
            name_buf = ctx.ReadBufferA(0);
            codec.assign(reinterpret_cast<const char*>(name_buf.data()),
                         strnlen(reinterpret_cast<const char*>(name_buf.data()), name_buf.size()));
        }
        if (name_buf.empty() && !ctx.BufferDescriptorX().empty()) {
            name_buf = ctx.ReadBufferX(0);
            codec.assign(reinterpret_cast<const char*>(name_buf.data()),
                         strnlen(reinterpret_cast<const char*>(name_buf.data()), name_buf.size()));
        }
        if (!name_buf.empty()) {
            if (codec.empty()) {
                const std::string_view sv{reinterpret_cast<const char*>(name_buf.data()), name_buf.size()};
                for (const auto& candidate : {"video/avc", "video/vp9", "video/vp8", "video/hevc"}) {
                    if (sv.find(candidate) != std::string_view::npos) {
                        codec = candidate;
                        break;
                    }
                }
            }
            if (codec.empty()) {
                LOG_INFO(Service, "{} configure: no codec name in {:02x}", GetServiceName(),
                         fmt::join(name_buf, " "));
            }
        }
        Log(ctx, "configure");
        LOG_INFO(Service, "{} configure codec \"{}\" {}x{} rate {}", GetServiceName(), codec, w[5],
                 w[6], w[7]);
        {
            std::scoped_lock lk{m_mutex};
            if (!codec.empty() && codec != m_codec) {
                m_parameter_sets.clear();
            }
            m_codec = std::move(codec);
            m_width = w[5];
            m_height = w[6];
            m_clock.Reset();
            const auto* process = ctx.GetThread().GetOwnerProcess();
            m_movie_program_id = process ? process->GetProgramId() : 0;
        }
        if (!m_worker.joinable()) {
            m_worker = std::thread{[this] { DecodeLoop(); }};
        }
        TipcReplyWords(ctx, {});
    }

    void GetEvent(HLERequestContext& ctx) {
        Log(ctx, "event");
        if (m_event == nullptr) {
            m_event = m_context.CreateEvent(fmt::format("{}:Ready", GetServiceName()));
            {
                std::scoped_lock lk{m_ready->mutex};
                m_ready->event = m_event;
            }
            m_ready_timer = Core::Timing::CreateEvent(
                "nx2:vdec ready",
                [ready = m_ready, &kernel = system.Kernel()](
                    s64, std::chrono::nanoseconds) -> std::optional<std::chrono::nanoseconds> {
                    ready->Signal(kernel);
                    return std::nullopt;
                });
            constexpr std::chrono::nanoseconds ReadyInterval{std::chrono::milliseconds{4}};
            system.CoreTiming().ScheduleLoopingEvent(ReadyInterval, ReadyInterval, m_ready_timer);
        }
        m_ready->Signal(system.Kernel());
        IPC::ResponseBuilder rb{ctx, 2, 1, 0};
        rb.Push(ResultSuccess);
        rb.PushCopyObjects(ctx, m_event->GetReadableEvent());
    }

    std::array<u32, 4> HandOut(u32 image, std::optional<Fence> release_fence) {
        if (m_syncpoint == NoSyncpoint) {
            m_syncpoint = NvdrvSyncpoints().AllocateSyncpoint(false);
            m_sync_base = system.Host1x().GetSyncpointManager().GetGuestSyncpointValue(m_syncpoint);
            LOG_INFO(Service, "{} counts decoded frames on syncpoint {} from {}",
                     GetServiceName(), m_syncpoint, m_sync_base);
        }
        u32 value;
        std::optional<std::pair<u32, u32>> advance;
        std::unique_lock sp_lk{m_syncpoint_mutex};
        {
            std::scoped_lock lk{m_mutex};
            if (release_fence) {
                m_clock.Released(HostTimeUs(), Core::g_nx2_present_count.load(std::memory_order_relaxed),
                                 image, m_frame_interval);
            }
            m_free.push_back(image);
            m_registered.insert(image);
            if (release_fence) {
                m_release_fences[image] = *release_fence;
            }
            static const bool release_now = [] {
                const char* env_value = std::getenv("EDEN_NX2_VDEC_EOS_RELEASE_NOW");
                return env_value != nullptr && env_value[0] != '0';
            }();
            if (release_now && release_fence && m_stream_ended && m_inputs.Empty() &&
                m_decoded.empty()) {
                const u32 reached = static_cast<u32>(
                    system.Host1x().GetSyncpointManager().GetGuestSyncpointValue(m_syncpoint));
                m_sync_base = reached;
                m_handed = 0;
                value = reached;
            } else {
                value = m_sync_base + ++m_handed;
                if (release_fence && !m_ready->IsRunning()) {
                    advance = TakeHandedFences();
                }
            }
        }
        if (advance) {
            AdvanceSyncpoint(*advance);
        }
        sp_lk.unlock();
        NotifyWorker();
        return {~m_syncpoint, 0, value, 0};
    }

    void RegisterBuffer(HLERequestContext& ctx) {
        Log(ctx, "register output");
        const auto handle = HandOut(ctx.CommandBuffer()[2], std::nullopt);
        TipcReplyWords(ctx, {handle[0], handle[1], handle[2], handle[3]});
    }

    void ReleaseBuffer(HLERequestContext& ctx) {
        const auto* w = ctx.CommandBuffer();
        Log(ctx, "release output");
        const auto handle = HandOut(w[2], Fence{~w[4], w[6]});
        TipcReplyWords(ctx, {handle[0], handle[1], handle[2], handle[3]});
    }

    void UnregisterBuffer(HLERequestContext& ctx) {
        Log(ctx, "unregister output");
        const u32 image = ctx.CommandBuffer()[2];
        {
            std::scoped_lock lk{m_mutex};
            std::erase(m_free, image);
            m_registered.erase(image);
            m_clock.Unregister(image);
            m_release_fences.erase(image);
            m_completed_free.erase(image);
        }
        TipcReplyWords(ctx, {});
    }

    void SubmitInput(HLERequestContext& ctx) {
        const auto* w = ctx.CommandBuffer();
        const size_t words = 2 + 3 * ctx.BufferDescriptorA().size();
        const u64 pts = u64{w[words]} | (u64{w[words + 1]} << 32);
        const bool end = (w[words + 2] & 0xFF) != 0;
        Log(ctx, "submit");
        Input input{{}, pts, end};
        if (!ctx.BufferDescriptorA().empty()) {
            const auto data = ctx.ReadBufferA(0);
            input.data.assign(data.begin(), data.end());
        }
        {
            std::scoped_lock lk{m_mutex};
            const bool accepted = m_inputs.Submit(std::move(input));
            m_ready->room.store(m_inputs.HasRoom(), std::memory_order_relaxed);
            if (!accepted) {
                constexpr Result busy{ErrorModule::HwOpus, 3603};
                IPC::ResponseBuilder rb{ctx, 2};
                rb.PushRaw<u32>(busy.raw);
                return;
            }
            m_stream_ended = false;
        }
        NotifyWorker();
        const u64 id = ++m_submitted;
        TipcReplyWords(ctx, {static_cast<u32>(id), static_cast<u32>(id >> 32)});
    }

    void Flush(HLERequestContext& ctx) {
        Log(ctx, ctx.GetCommand() == 8 ? "flush" : "stop");
        if (ctx.GetCommand() == 207) {
            m_ready->SetRunning(system.Kernel(), false);
        }
        std::optional<std::pair<u32, u32>> advance;
        std::unique_lock sp_lk{m_syncpoint_mutex};
        {
            std::scoped_lock lk{m_mutex};
            m_inputs.Clear();
            m_flush = true;
            m_stream_ended = false;
            m_clock.Reset();
            m_ready->room.store(true, std::memory_order_relaxed);
            if (ctx.GetCommand() == 207) {
                advance = TakeHandedFences();
            }
        }
        if (advance) {
            AdvanceSyncpoint(*advance);
        }
        sp_lk.unlock();
        NotifyWorker();
        TipcReplyWords(ctx, {});
    }

    void Finalize(HLERequestContext& ctx) {
        Log(ctx, "finalize");
        m_ready->SetRunning(system.Kernel(), false);
        std::optional<std::pair<u32, u32>> advance;
        std::unique_lock sp_lk{m_syncpoint_mutex};
        {
            std::scoped_lock lk{m_mutex};
            advance = TakeHandedFences();
            m_clock.Reset();
        }
        if (advance) {
            AdvanceSyncpoint(*advance);
        }
        sp_lk.unlock();
        TipcReplyWords(ctx, {});
    }

    static bool PacingEnabled() {
        static const bool enabled = [] {
            const char* value = std::getenv("EDEN_NX2_VDEC_PACE");
            return value == nullptr || value[0] != '0';
        }();
        return enabled;
    }

    s64 HostTimeUs() const {
        if (Core::Det::ModeActive()) {
            return system.CoreTiming().GetGlobalTimeNs().count() / 1000;
        }
        return std::chrono::duration_cast<std::chrono::microseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }

    bool DropOvertakenFrames() {
        if (!PacingEnabled() || m_decoded.empty()) {
            return false;
        }
        const auto due = m_clock.Due(HostTimeUs(), system.CoreTiming().LastResumeTick());
        if (!due || m_decoded.front().pts < m_clock.LastPts() ||
            ClientHeldImages() > MaxHeldForPacing) {
            m_dropped_in_a_row = 0;
            return false;
        }
        while (m_decoded.size() >= 2 && m_dropped_in_a_row < MaxDroppedInARow) {
            const Decoded& front = m_decoded[0];
            const Decoded& next = m_decoded[1];
            if (front.end || !front.picture || next.pts <= front.pts || next.pts > *due) {
                break;
            }
            m_decoded.pop_front();
            ++m_frames_dropped;
            ++m_dropped_in_a_row;
        }
        const Decoded& front = m_decoded.front();
        return m_decoded.size() == 1 && !m_inputs.Empty() && !front.end &&
               m_dropped_in_a_row < MaxDroppedInARow && front.pts < *due &&
               m_frame_interval < *due - front.pts;
    }

    size_t ClientHeldImages() const {
        const size_t ours = m_free.size() + m_outputs.size();
        return m_registered.size() > ours ? m_registered.size() - ours : 0;
    }

    std::optional<std::pair<u32, u32>> TakeHandedFences() {
        if (m_syncpoint == NoSyncpoint) {
            return std::nullopt;
        }
        m_completed_free.insert(m_free.begin(), m_free.end());
        m_writing_completed |= m_writing;
        return std::pair{m_syncpoint, m_sync_base + m_handed};
    }

    void AdvanceSyncpoint(std::pair<u32, u32> fence) {
        auto& syncpoints = system.Host1x().GetSyncpointManager();
        u32 current = static_cast<u32>(syncpoints.GetGuestSyncpointValue(fence.first));
        while (static_cast<s32>(fence.second - current) > 0) {
            syncpoints.IncrementGuest(fence.first);
            ++current;
        }
    }

    void GetOutputInfo(HLERequestContext& ctx) {
        Log(ctx, "output info");
        if (Core::Det::ModeActive()) {
            NotifyWorker();
        }
        std::optional<Output> output;
        {
            std::scoped_lock lk{m_mutex};
            if (!m_outputs.empty()) {
                output = m_outputs.front();
                m_outputs.pop_front();
                const u64 interval = m_last_decoded_pts > output->pts ? m_frame_interval : 0;
                m_clock.Acquired(HostTimeUs(), output->pts, system.CoreTiming().LastResumeTick(),
                                 Core::g_nx2_present_count.load(std::memory_order_relaxed),
                                 output->image, interval);
            }
        }
        if (!output) {
            IPC::ResponseBuilder rb{ctx, 2};
            rb.PushRaw<u32>(0x1c286f);
            return;
        }
        const u64 pts_ns = output->pts * 1000;
        TipcReplyWords(ctx, {output->image, output->width, output->height, output->width,
                             output->height, 0, static_cast<u32>(pts_ns),
                             static_cast<u32>(pts_ns >> 32), output->end ? 1U : 0U, 0, 0, 0, 0,
                             0, 0, 0});
    }

    void NotifyWorker() {
        if (Core::Det::ModeActive()) {
            std::scoped_lock lk{m_mutex};
            m_idle = false;
        }
        m_cv.notify_one();
        WaitDecodeIdle();
    }

    void WaitDecodeIdle() {
        if (!Core::Det::ModeActive() || !m_worker.joinable()) {
            return;
        }
        auto limit = std::chrono::steady_clock::now() + std::chrono::seconds{5};
        const auto boundary = Core::Det::BoundaryDeadline();
        const bool bounded = boundary.has_value() && *boundary < limit;
        if (bounded) {
            limit = *boundary;
        }
        std::unique_lock lk{m_mutex};
        if (!m_idle_cv.wait_until(lk, limit, [this] { return m_idle; })) {
            if (bounded) {
                Core::Det::NoteBoundaryStall();
                LOG_WARNING(Service,
                            "{} decode thread still busy at the held request deadline "
                            "(deterministic mode)",
                            GetServiceName());
            } else {
                LOG_ERROR(Service, "{} decode thread still busy after 5 s (deterministic mode)",
                          GetServiceName());
            }
        }
    }

    bool FreeImageReady() const {
        if (m_free.empty()) {
            return false;
        }
        if (!Core::Det::ModeActive()) {
            return true;
        }
        const auto it = m_release_fences.find(m_free.front());
        return it == m_release_fences.end() || it->second.syncpoint >= HostSyncpoints ||
               system.Host1x().GetSyncpointManager().IsReadyGuest(it->second.syncpoint,
                                                                  it->second.value);
    }

    void DecodeLoop() {
        Common::SetCurrentThreadName("nx2:vdec");
        std::unique_ptr<Tegra::Host1x::Nx2VideoDecoder> decoder;
        std::vector<Tegra::Host1x::Nx2Picture> pictures;
        std::vector<u8> bytes;
        std::unique_lock lk{m_mutex};
        u32 armed_syncpoint{HostSyncpoints};
        u32 armed_value{};
        while (true) {
            const auto has_work = [&] {
                return m_quit ||
                       (!m_save_hold &&
                        (m_flush || (!m_decoded.empty() && FreeImageReady()) ||
                         (!m_inputs.Empty() && m_decoded.size() < MaxDecodedAhead)));
            };
            while (!has_work()) {
                if (Core::Det::ModeActive() && !m_decoded.empty() && !m_free.empty()) {
                    if (const auto it = m_release_fences.find(m_free.front());
                        it != m_release_fences.end() && it->second.syncpoint < HostSyncpoints &&
                        (armed_syncpoint != it->second.syncpoint ||
                         armed_value != it->second.value)) {
                        const Fence fence = it->second;
                        armed_syncpoint = fence.syncpoint;
                        armed_value = fence.value;
                        lk.unlock();
                        system.Host1x().GetSyncpointManager().RegisterGuestAction(
                            fence.syncpoint, fence.value, [wake = m_release_wake] {
                                bool scheduled = false;
                                {
                                    std::scoped_lock wake_lk{wake->mutex};
                                    if (wake->alive && wake->owner != nullptr) {
                                        {
                                            std::scoped_lock owner_lk{wake->owner->m_mutex};
                                            wake->owner->m_idle = false;
                                        }
                                        wake->owner->m_cv.notify_all();
                                        scheduled = true;
                                    }
                                }
                                if (scheduled && Core::Det::ModeActive()) {
                                    Core::Det::DeferToBoundary([wake] {
                                        INx2VideoSession* owner = nullptr;
                                        {
                                            std::scoped_lock wake_lk{wake->mutex};
                                            if (!wake->alive || wake->owner == nullptr) {
                                                return;
                                            }
                                            owner = wake->owner;
                                            ++wake->active_drains;
                                        }
                                        owner->WaitDecodeIdle();
                                        {
                                            std::scoped_lock wake_lk{wake->mutex};
                                            if (--wake->active_drains == 0) {
                                                wake->drained_cv.notify_all();
                                            }
                                        }
                                    });
                                }
                            });
                        lk.lock();
                        continue;
                    }
                }
                m_idle = true;
                if (Core::Det::ModeActive() || Core::SaveState::Enabled()) {
                    m_idle_cv.notify_all();
                }
                m_cv.wait(lk);
            }
            m_idle = false;
            if (m_quit) {
                m_idle = true;
                m_idle_cv.notify_all();
                return;
            }
            if (m_flush) {
                m_flush = false;
                m_decoded.clear();
                m_last_decoded_pts = 0;
                m_frame_interval = 16'667;
                m_dropped_in_a_row = 0;
                if (MkwMovieActivity::IsLargeMovie(m_movie_program_id, m_width)) {
                    m_objects->mkw_movie_activity.Reset();
                }
                if (decoder) {
                    lk.unlock();
                    decoder->Reset();
                    lk.lock();
                }
                continue;
            }
            if (!m_decoded.empty() && FreeImageReady() && !DropOvertakenFrames()) {
                m_dropped_in_a_row = 0;
                Decoded frame = std::move(m_decoded.front());
                m_decoded.pop_front();
                const u32 image = m_free.front();
                m_free.pop_front();
                bool fence_passed = m_completed_free.erase(image) != 0;
                m_writing = true;
                m_writing_completed = false;
                std::optional<Fence> fence;
                if (const auto it = m_release_fences.find(image); it != m_release_fences.end()) {
                    fence = it->second;
                    m_release_fences.erase(it);
                }
                lk.unlock();
                if (fence) {
                    WaitForRelease(*fence);
                }
                const auto [width, height] = WriteImage(decoder.get(), image, frame, bytes);
                std::unique_lock sp_lk{m_syncpoint_mutex};
                lk.lock();
                if (!m_flush && frame.picture && frame.picture->frame &&
                    MkwMovieActivity::IsLargeMovie(m_movie_program_id, frame.picture->width)) {
                    m_objects->mkw_movie_activity.RecordFrame(MkwMovieNow(system));
                }
                m_outputs.push_back({image, width, height, frame.pts, frame.end});
                if (frame.end && !m_flush) {
                    m_inputs.EndDelivered();
                    m_stream_ended = m_inputs.Empty();
                    m_ready->room.store(!m_stream_ended && m_inputs.HasRoom(),
                                        std::memory_order_relaxed);
                }
                m_writing = false;
                fence_passed |= m_writing_completed;
                const bool increment_sync = !fence_passed;
                const u32 syncpoint = m_syncpoint;
                ++m_frames_out;
                if (m_frames_out == 1 || (m_frames_out % 600) == 0 || frame.end) {
                    LOG_INFO(Service,
                             "{} frame {} ({}x{}, pts {} us{}) in image {}, {} late dropped, "
                             "client holds {} of {} images",
                             GetServiceName(), m_frames_out, width, height, frame.pts,
                             frame.end ? ", end of stream" : "", image, m_frames_dropped,
                             ClientHeldImages(), m_registered.size());
                }
                if (increment_sync) {
                    lk.unlock();
                    system.Host1x().GetSyncpointManager().IncrementGuest(syncpoint);
                    sp_lk.unlock();
                    lk.lock();
                }
                continue;
            }
            Input input = m_inputs.Pop();
            m_ready->room.store(!m_stream_ended && m_inputs.HasRoom(), std::memory_order_relaxed);
            if (m_wait_keyframe) {
                const auto action =
                    input.end ? Tegra::Host1x::VideoRecoveryPacket::Keyframe
                              : Tegra::Host1x::ClassifyVideoRecoveryPacket(m_codec, input.data);
                if (action == Tegra::Host1x::VideoRecoveryPacket::Drop) {
                    ++m_keyframe_drops;
                    continue;
                }
                if (action == Tegra::Host1x::VideoRecoveryPacket::Keyframe) {
                    m_wait_keyframe = false;
                    if (!input.end) {
                        Tegra::Host1x::PrependVideoParameterSets(m_codec, m_parameter_sets,
                                                                 input.data);
                    }
                    LOG_INFO(Service,
                             "{} save state: decoding restarts at pts {} after {} inputs dropped",
                             GetServiceName(), input.pts, m_keyframe_drops);
                }
            }
            if (!input.end && Core::SaveState::Enabled()) {
                Tegra::Host1x::CollectVideoParameterSets(m_codec, input.data, m_parameter_sets);
            }
            std::string codec = m_codec;
            if (codec.empty() && Tegra::Host1x::IsH264Stream(input.data)) {
                codec = "video/avc";
                m_codec = codec;
                LOG_INFO(Service, "{} empty codec, detected H.264 stream: using \"{}\"",
                         GetServiceName(), codec);
            }
            lk.unlock();
            if (!decoder || decoder->Name() != codec) {
                decoder = std::make_unique<Tegra::Host1x::Nx2VideoDecoder>(codec);
            }
            pictures.clear();
            decoder->Decode(input.data, input.pts, pictures);
            if (input.end) {
                decoder->Drain(pictures);
            }
            if (!pictures.empty()) {
                system.GPU().RecordNx2VideoFrame();
            }
            lk.lock();
            if (m_flush) {
                continue;
            }
            for (auto& picture : pictures) {
                const u64 pts = picture.pts;
                if (pts > m_last_decoded_pts && pts - m_last_decoded_pts <= 100'000) {
                    m_frame_interval = pts - m_last_decoded_pts;
                    m_clock.SetInterval(m_last_decoded_pts, m_frame_interval);
                }
                m_last_decoded_pts = pts;
                m_decoded.push_back({std::move(picture), pts, false});
            }
            if (input.end) {
                if (m_decoded.empty() || m_decoded.back().end) {
                    m_decoded.push_back({std::nullopt, input.pts, true});
                } else {
                    m_decoded.back().end = true;
                }
            }
        }
    }

    void WaitForRelease(const Fence& fence) {
        if (fence.syncpoint >= HostSyncpoints) {
            return;
        }
        auto& syncpoints = system.Host1x().GetSyncpointManager();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{100};
        while (!syncpoints.IsReadyGuest(fence.syncpoint, fence.value) &&
               std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
    }

    std::pair<u32, u32> WriteImage(Tegra::Host1x::Nx2VideoDecoder* decoder, u32 image_id,
                                   const Decoded& frame, std::vector<u8>& bytes) {
        u64 address{};
        Nx2DecoderImageLayout layout{};
        bool block_linear{};
        {
            std::scoped_lock lk{m_objects->mutex};
            const auto image = m_objects->images.find(image_id);
            if (image == m_objects->images.end()) {
                return {m_width, m_height};
            }
            layout = Nx2CalculateDecoderImageLayout(image->second.preference.data());
            block_linear = image->second.gpu_read &&
                           layout.format != Tegra::Host1x::Nx2PictureFormat::Nv12;
            const auto memory = m_objects->memories.find(image->second.memory);
            if (memory != m_objects->memories.end() && memory->second.address != 0) {
                address = memory->second.address + image->second.offset;
            }
        }
        if (!frame.picture || decoder == nullptr || address == 0 ||
            system.ApplicationProcess() == nullptr) {
            return {std::min(m_width, layout.width), std::min(m_height, layout.height)};
        }
        const u32 width = std::min(frame.picture->width, layout.width);
        const u32 height = std::min(frame.picture->height, layout.height);
        bytes.resize(layout.size);
        auto& memory = system.ApplicationMemory();
        if (block_linear) {
            decoder->Render(*frame.picture, Tegra::Host1x::Nx2PictureFormat::Rgba8, width, height,
                            layout.pitch, 0, bytes);
            m_tiled.resize(layout.size);
            Tegra::Texture::SwizzleTexture(m_tiled, bytes, 4, static_cast<u32>(layout.pitch / 4),
                                           layout.height, 1, 4, 0, 1, true);
            memory.WriteBlock(address, m_tiled.data(), m_tiled.size());
            if (const auto device =
                    Nvidia::Devices::Nx2GpuMemoryRegistry::Get().DeviceAddressOf(address)) {
                system.GPU().InvalidateRegion(*device, m_tiled.size());
            }
            Core::NvnHle::Hle::Runtime::Instance().NotifyHostWrite(address, m_tiled.size());
            return {width, height};
        }
        decoder->Render(*frame.picture, layout.format, width, height, layout.pitch,
                        layout.chroma_offset, bytes);
        DumpFrame(bytes, layout, width, height);
        if (Settings::GetDebugKnobAt(VideoCommon::Nx2Knob::SkipMkwMovieUpload) &&
            width == 640 && height == 360 && layout.format == Tegra::Host1x::Nx2PictureFormat::Nv12 &&
            system.GetApplicationProcessProgramID() == Settings::MarioKartWorldProgramId &&
            Settings::values.renderer_backend.GetValue() == Settings::RendererBackend::Vulkan &&
            !Core::NvnHle::HleRunning()) {
            return {width, height};
        }
        memory.WriteBlock(address, bytes.data(), layout.pitch * height);
        if (layout.format == Tegra::Host1x::Nx2PictureFormat::Nv12) {
            memory.WriteBlock(address + layout.chroma_offset, bytes.data() + layout.chroma_offset,
                              layout.pitch * ((height + 1) / 2));
        }
        if (const auto device = Nvidia::Devices::Nx2GpuMemoryRegistry::Get().DeviceAddressOf(address)) {
            system.GPU().InvalidateRegion(*device, layout.size);
        }
        Core::NvnHle::Hle::Runtime::Instance().NotifyHostWrite(address, layout.size);
        return {width, height};
    }

    void DumpFrame(const std::vector<u8>& bytes, const Nx2DecoderImageLayout& layout, u32 width,
                   u32 height) {
        static const char* const directory = std::getenv("EDEN_NX2_VDEC_DUMP");
        if (directory == nullptr || (m_frames_out % 120) != 0) {
            return;
        }
        const u32 bpp = layout.format == Tegra::Host1x::Nx2PictureFormat::Nv12 ? 1 : 4;
        const u32 w = width / 4;
        const u32 h = height / 4;
        const std::string path = fmt::format("{}/nx2-vdec-{:05}.pgm", directory, m_frames_out + 1);
        if (std::FILE* file = std::fopen(path.c_str(), "wb")) {
            std::fprintf(file, "P5 %u %u 255\n", w, h);
            for (u32 y = 0; y < h; ++y) {
                for (u32 x = 0; x < w; ++x) {
                    std::fputc(bytes[y * 4 * layout.pitch + x * 4 * bpp], file);
                }
            }
            std::fclose(file);
        }
    }

    KernelHelpers::ServiceContext m_context;
    std::shared_ptr<Nx2NativeObjects> m_objects;
    Kernel::KEvent* m_event{};
    std::shared_ptr<Nx2VideoReadyState> m_ready = std::make_shared<Nx2VideoReadyState>();
    std::shared_ptr<Core::Timing::EventType> m_ready_timer;
    u64 m_submitted{};
    u32 m_syncpoint{NoSyncpoint};
    u32 m_sync_base{};
    std::vector<u8> m_tiled;

    struct ReleaseWake {
        std::mutex mutex;
        std::condition_variable drained_cv;
        bool alive{true};
        u32 active_drains{};
        INx2VideoSession* owner{};
    };
    std::shared_ptr<ReleaseWake> m_release_wake = std::make_shared<ReleaseWake>();
    std::mutex m_syncpoint_mutex;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::condition_variable m_idle_cv;
    bool m_idle{true};
    std::string m_codec;
    u32 m_width{};
    u32 m_height{};
    u64 m_movie_program_id{};
    u32 m_handed{};
    u64 m_frames_out{};
    u64 m_frames_dropped{};
    Nx2MovieClock m_clock;
    u64 m_frame_interval{16667};
    u64 m_last_decoded_pts{};
    u32 m_dropped_in_a_row{};
    Nx2VideoInputQueue m_inputs;
    std::deque<Decoded> m_decoded;
    std::deque<u32> m_free;
    std::map<u32, Fence> m_release_fences;
    std::set<u32> m_completed_free;
    bool m_writing{};
    bool m_writing_completed{};
    std::deque<Output> m_outputs;
    std::set<u32> m_registered;
    bool m_stream_ended{};
    bool m_flush{};
    bool m_quit{};
    bool m_save_hold{};
    bool m_wait_keyframe{};
    u64 m_keyframe_drops{};
    std::vector<std::vector<u8>> m_parameter_sets;
    static_assert(Tegra::Host1x::MaxVideoParameterSets ==
                      Core::SaveState::ServiceBlobs::Nx2VideoState::MaxParameterSets &&
                  Tegra::Host1x::MaxVideoParameterSetSize ==
                      Core::SaveState::ServiceBlobs::Nx2VideoState::MaxParameterSetSize);
    bool m_pending_worker_start{};
    std::thread m_worker;
};

class INx2GraphicsSystemSession final : public ServiceFramework<INx2GraphicsSystemSession> {
public:
    explicit INx2GraphicsSystemSession(Core::System& system_)
        : ServiceFramework{system_, "nx2:gsv"}, m_context{system_, "nx2:gsv"} {
        RegisterHandlersTipc({
            {4, &INx2GraphicsSystemSession::Stub, "BootWithRemoteMemory"},
            {5, &INx2GraphicsSystemSession::Stub, "Unknown5"},
            {101, &INx2GraphicsSystemSession::Stub, "CreateContext"},
            {202, &INx2GraphicsSystemSession::OpenSyncptSession, "InitializeSyncptContext"},
            {204, &INx2GraphicsSystemSession::AttachSyncptMemory, "AttachSyncptMemory (guessed)"},
            {305, &INx2GraphicsSystemSession::OpenViSession, "InitializeDisplayContext"},
            {497, &INx2GraphicsSystemSession::OpenGpuSession, "CreateGpuSessionWithRemoteMemory"},
            {111, &INx2GraphicsSystemSession::CreateNativeMemory, "CreateNativeMemory"},
            {112, &INx2GraphicsSystemSession::DestroyNativeMemory, "DestroyNativeMemory"},
            {114, &INx2GraphicsSystemSession::BindNativeMemory, "CreateNativeMemoryBlock"},
            {314, &INx2GraphicsSystemSession::ConfigureWindowImagePool, "DestroyNativeWindowAliasImagePool"},
            {315, &INx2GraphicsSystemSession::ConfigureWindowImagePool, "CreateNativeWindowAliasImagePool"},
            {423, &INx2GraphicsSystemSession::BindNativeGpuMemory, "BindNativeGpuMemory"},
            {429, &INx2GraphicsSystemSession::CreateNativeImage, "CreateNativeImage"},
            {430, &INx2GraphicsSystemSession::DestroyNativeImage, "DestroyNativeImage"},
            {426, &INx2GraphicsSystemSession::QueryNativeImage, "MapNativeImage"},
            {427, &INx2GraphicsSystemSession::UnmapNativeImage, "UnmapNativeImage"},
            {428, &INx2GraphicsSystemSession::QueryNativeImage, "QueryNativeImage"},
            {435, &INx2GraphicsSystemSession::CalculateNativeImageSize, "CalculateNativeImageSize"},
            {1402, &INx2GraphicsSystemSession::OpenNvsrvSession, "CreateNvDrv2UserSessionWithRemoteMemory"},
            {1510, &INx2GraphicsSystemSession::CalculateRequirements, "CalculateRequirements"},
            {991, &INx2GraphicsSystemSession::CalculateDecoderImagePoolBuffer,
             "CalculateDecoderImagePoolBuffer"},
            {901, &INx2GraphicsSystemSession::Stub, "CreateVideoDecoderContext"},
            {902, &INx2GraphicsSystemSession::OpenVideoSession, "InitializeVideoDecoderContext"},
            {905, &INx2GraphicsSystemSession::OpenVideoSession, "InitializeVideoDecoderContext2"},
            {906, &INx2GraphicsSystemSession::OpenVideoSession, "OpenVideoDecoderSessionWithVersion"},
            {1001, &INx2GraphicsSystemSession::Stub, "CreateVideoEncoderContext"},
            {1002, &INx2GraphicsSystemSession::OpenVideoSession, "InitializeVideoEncoderContext"},
            {601, &INx2GraphicsSystemSession::Stub, "CreateCameraContext"},
            {602, &INx2GraphicsSystemSession::OpenCameraSession, "InitializeCameraContext"},
            {1201, &INx2GraphicsSystemSession::Stub, "CreateChatContext"},
            {1202, &INx2GraphicsSystemSession::OpenChatSession, "InitializeChatContext"},
            {1211, &INx2GraphicsSystemSession::CreateNativeImage, "CreateImagePool"},
            {1291, &INx2GraphicsSystemSession::CalculateChatImagePoolSize,
             "CalculateRequiredBufferMemory"},
            {911, &INx2GraphicsSystemSession::CreateDecoderImage, "InitializeDecoderImagePool"},
            {912, &INx2GraphicsSystemSession::DestroyNativeImage, "FinalizeDecoderImagePool"},
            {961, &INx2GraphicsSystemSession::GetCpuImageDescriptor, "GetCpuUserImageDescriptor"},
            {11, &INx2GraphicsSystemSession::RegisterClientHandle, "SetCurrentProcessHandle"},
            {113, &INx2GraphicsSystemSession::StubReplyZeroed, "CreateNativeMemoryBlockByTransferMemory"},
            {115, &INx2GraphicsSystemSession::QueryGrantedFeatures, "BootNativeMemoryManagement"},
            {120, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown120"},
            {121, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown121"},
            {122, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown122"},
            {123, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown123"},
            {124, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown124"},
            {125, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown125"},
            {126, &INx2GraphicsSystemSession::GetSessionFlag, "GetSessionFlag"},
            {131, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown131"},
            {133, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown133"},
            {187, &INx2GraphicsSystemSession::StubReplyZeroed, "QueryNativeMemoryNvsNvRmMemIdForDebug"},
            {201, &INx2GraphicsSystemSession::CheckPermission, "CreateSyncptContext"},
            {211, &INx2GraphicsSystemSession::StubReplyZeroed, "CreateDebugSyncDevice"},
            {212, &INx2GraphicsSystemSession::StubReplyZeroed, "DestroyDebugSyncDevice"},
            {213, &INx2GraphicsSystemSession::StubReplyZeroed, "CreateDebugSyncCounter"},
            {214, &INx2GraphicsSystemSession::StubReplyZeroed, "DestroyDebugSyncCounter"},
            {215, &INx2GraphicsSystemSession::StubReplyZeroed, "ReportDebugSyncCounterValue"},
            {301, &INx2GraphicsSystemSession::CheckPermission, "CreateDisplayContext"},
            {303, &INx2GraphicsSystemSession::StubReplyZeroed, "DestroyDisplayContext"},
            {311, &INx2GraphicsSystemSession::CreateNativeImage, "CreateFeatureImagePool311"},
            {312, &INx2GraphicsSystemSession::DestroyNativeImage, "DestroyFeatureImagePool312"},
            {321, &INx2GraphicsSystemSession::CreateNativeImage, "CreateFeatureImagePool321"},
            {361, &INx2GraphicsSystemSession::GetCpuImageDescriptor, "GetFeatureCpuImageDescriptor361"},
            {391, &INx2GraphicsSystemSession::CalculateChatImagePoolSize, "CalculateRequiredBufferMemory"},
            {401, &INx2GraphicsSystemSession::CheckPermission, "CreateGpuContext"},
            {402, &INx2GraphicsSystemSession::CheckPermission, "InitializeGpuContext"},
            {403, &INx2GraphicsSystemSession::CheckPermission, "DestroyGpuContext"},
            {424, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown424"},
            {425, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown425"},
            {427, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown427"},
            {434, &INx2GraphicsSystemSession::AttachGpuAddressSpace, "ExistsAddressSpace"},
            {436, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown436"},
            {461, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown461"},
            {462, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown462"},
            {463, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown463"},
            {464, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown464"},
            {465, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown465"},
            {466, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown466"},
            {467, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown467"},
            {468, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown468"},
            {493, &INx2GraphicsSystemSession::StubReplyZeroed, "CreateUserlandDebuggerSession"},
            {494, &INx2GraphicsSystemSession::CheckPermission, "CheckPermission494"},
            {603, &INx2GraphicsSystemSession::StubReplyZeroed, "DestroyCameraContext"},
            {612, &INx2GraphicsSystemSession::DestroyNativeImage, "DestroyOutputBufferPool"},
            {613, &INx2GraphicsSystemSession::StubReplyZeroed, "CreateAliasOutputBufferPool"},
            {614, &INx2GraphicsSystemSession::StubReplyZeroed, "DestroyAliasOutputBufferPool"},
            {615, &INx2GraphicsSystemSession::CreateNativeImage, "CreateOutputBufferPool"},
            {691, &INx2GraphicsSystemSession::CalculateChatImagePoolSize, "CalculateImageArraySize"},
            {801, &INx2GraphicsSystemSession::CheckPermission, "CheckPermission801"},
            {802, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown802"},
            {803, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown803"},
            {811, &INx2GraphicsSystemSession::CreateNativeImage, "CreateFeatureImagePool811"},
            {812, &INx2GraphicsSystemSession::DestroyNativeImage, "DestroyFeatureImagePool812"},
            {813, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown813"},
            {814, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown814"},
            {861, &INx2GraphicsSystemSession::GetCpuImageDescriptor, "GetFeatureCpuImageDescriptor861"},
            {891, &INx2GraphicsSystemSession::CalculateChatImagePoolSize, "CalculateFeatureImagePoolSize891"},
            {1003, &INx2GraphicsSystemSession::StubReplyZeroed, "DestroyVideoEncoderContext"},
            {1011, &INx2GraphicsSystemSession::StubReplyZeroed, "InitializeEncoderImagePool"},
            {1012, &INx2GraphicsSystemSession::StubReplyZeroed, "FinalizeEncoderImagePool"},
            {1091, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown1091"},
            {1101, &INx2GraphicsSystemSession::CheckPermission, "CreateGraphicsFrameContext"},
            {1102, &INx2GraphicsSystemSession::CheckPermission, "InitializeGraphicsFrameContext"},
            {1111, &INx2GraphicsSystemSession::SetFeatureVersion, "SetGraphicsFrameLengthMode"},
            {1112, &INx2GraphicsSystemSession::StubReplyZeroed, "SetGraphicsFrameRestartMode"},
            {1113, &INx2GraphicsSystemSession::StubReplyZeroed, "SetGraphicsFrameGpuTimesliceMode"},
            {1121, &INx2GraphicsSystemSession::OpenGpuTimeSession, "OpenGpuTimeSession"},
            {1203, &INx2GraphicsSystemSession::StubReplyZeroed, "DestroyChatContext"},
            {1212, &INx2GraphicsSystemSession::DestroyNativeImage, "DestroyImagePool"},
            {1501, &INx2GraphicsSystemSession::CheckPermission, "CreateInterModuleImageContext"},
            {1502, &INx2GraphicsSystemSession::CheckPermission, "InitializeInterModuleImageContext"},
            {1503, &INx2GraphicsSystemSession::CheckPermission, "CheckPermission1503"},
            {1601, &INx2GraphicsSystemSession::CheckPermission, "CheckPermission1601"},
            {1602, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown1602"},
            {1603, &INx2GraphicsSystemSession::StubReplyZeroed, "Unknown1603"},
            {1611, &INx2GraphicsSystemSession::CreateNativeImage, "CreateFeatureImagePool1611"},
            {1612, &INx2GraphicsSystemSession::DestroyNativeImage, "DestroyFeatureImagePool1612"},
            {1691, &INx2GraphicsSystemSession::CalculateChatImagePoolSize, "CalculateFeatureImagePoolSize1691"},
        });
        Nx2NativeImageDirectory::Get().Add(
            this, [objects = std::weak_ptr<Nx2NativeObjects>{m_objects}](u32 handle) {
                const auto locked = objects.lock();
                return locked ? Nx2DescribeNativeImage(*locked, handle) : std::nullopt;
            });
    }

    ~INx2GraphicsSystemSession() override {
        Nx2NativeImageDirectory::Get().Remove(this);
        if (m_syncpt_memory != nullptr) {
            system.Host1x().GetSyncpointManager().SetGuestMirror({});
        }
        if (m_syncpt_poll) {
            system.CoreTiming().UnscheduleEvent(m_syncpt_poll);
        }
        for (auto* event : m_syncpt_events) {
            if (event != nullptr) {
                m_context.CloseEvent(event);
            }
        }
    }

private:
    void CheckPermission(HLERequestContext& ctx) {
        LOG_DEBUG(Service, "nx2:gsv TIPC {} permission check", ctx.GetCommand());
        TipcReplyWords(ctx, {});
    }

    void QueryGrantedFeatures(HLERequestContext& ctx) {
        const auto* w = ctx.CommandBuffer();
        LOG_INFO(Service, "nx2:gsv TIPC 115 features {:#x}", u64{w[2]} | (u64{w[3]} << 32));
        TipcReplyWords(ctx, {w[2], w[3]});
    }

    void GetSessionFlag(HLERequestContext& ctx) {
        TipcReplyWords(ctx, {0});
    }

    void AttachGpuAddressSpace(HLERequestContext& ctx) {
        const u32 id = ctx.CommandBuffer()[2];
        LOG_INFO(Service, "nx2:gsv TIPC 434 address space {:#x}", id);
        m_address_spaces.insert(id);
        TipcReplyWords(ctx, {});
    }

    void RegisterClientHandle(HLERequestContext& ctx) {
        if (m_client_handle_registered) {
            LOG_WARNING(Service, "nx2:gsv TIPC 11 called twice");
            IPC::ResponseBuilder rb{ctx, 2};
            rb.Push(ResultUnknown);
            return;
        }
        m_client_handle_registered = true;
        TipcReplyWords(ctx, {});
    }

    void SetFeatureVersion(HLERequestContext& ctx) {
        LOG_INFO(Service, "nx2:gsv TIPC 1111 value {:#x}", ctx.CommandBuffer()[2]);
        TipcReplyWords(ctx, {});
    }

    std::set<u32> m_address_spaces;
    bool m_client_handle_registered = false;

    static size_t TipcDataOffset(const u32* cmd_buf) {
        if ((cmd_buf[1] & 0x80000000) == 0) {
            return 2;
        }
        const u32 desc = cmd_buf[2];
        return 3 + ((desc & 1) ? 2 : 0) + ((desc >> 1) & 0xF) + ((desc >> 5) & 0xF);
    }

    void Stub(HLERequestContext& ctx) {
        const auto* cmd_buf = ctx.CommandBuffer();
        LOG_WARNING(Service, "(STUBBED) nx2:gsv TIPC {} [2]={:#x} [3]={:#x} [4]={:#x} [5]={:#x}",
                    ctx.GetCommand(), cmd_buf[2], cmd_buf[3], cmd_buf[4], cmd_buf[5]);
        IPC::ResponseBuilder rb{ctx, 2};
        rb.Push(ResultSuccess);
    }

    void OpenVideoSession(HLERequestContext& ctx) {
        const auto* w = ctx.CommandBuffer();
        const bool second = ctx.GetCommand() == 1002;
        LOG_INFO(Service, "nx2:gsv TIPC {} [2]={:#x} [3]={:#x} [4]={:#x}, returning a video decoder session",
                 ctx.GetCommand(), w[2], w[3], w[4]);
        ReturnRawSession(system, ctx,
                         std::make_shared<INx2VideoSession>(system, m_objects,
                                                            second ? "nx2:vdec2" : "nx2:vdec"));
    }

    void OpenCameraSession(HLERequestContext& ctx) {
        LOG_WARNING(Service, "(STUBBED) nx2:gsv TIPC 602, returning a nx2:camera session");
        ReturnRawSession(system, ctx, std::make_shared<INx2CameraSession>(system));
    }

    void OpenChatSession(HLERequestContext& ctx) {
        LOG_WARNING(Service, "(STUBBED) nx2:gsv TIPC 1202, returning a nx2:chat session");
        ReturnRawSession(system, ctx, std::make_shared<INx2ChatGsvSession>(system));
    }

    void OpenGpuTimeSession(HLERequestContext& ctx) {
        LOG_INFO(Service, "nx2:gsv TIPC 1121, returning a nx2:gputime session");
        ReturnRawSession(system, ctx, std::make_shared<INx2GpuTimeSession>(system));
    }

    void OpenSyncptSession(HLERequestContext& ctx) {
        LOG_WARNING(Service, "(STUBBED) nx2:gsv TIPC 202, returning a nx2:syncpt session");
        ReturnRawSession(system, ctx, std::make_shared<INx2SyncptSession>(system));
    }

    static constexpr u32 SyncptValuesOffset = 0x40;
    static constexpr u32 SyncptRoSummaryOffset = 0x1040;
    static constexpr u32 SyncptRoBitsOffset = 0x1100;
    static constexpr u32 SyncptRwSummaryOffset = 0x0;
    static constexpr u32 SyncptRwBitsOffset = 0x100;
    static constexpr u32 HostSyncpoints = 192;

    void AttachSyncptMemory(HLERequestContext& ctx) {
        const auto* cmd_buf = ctx.CommandBuffer();
        const size_t data = TipcDataOffset(cmd_buf);
        const u32 version_requested = cmd_buf[data];
        const u32 max_syncpoints = std::min<u32>(cmd_buf[data + 1], (0x1000 - 0x40) / 8);
        LOG_WARNING(Service, "(STUBBED) nx2:gsv TIPC 204, version={} max_syncpoints={:#x}",
                    version_requested, max_syncpoints);

        auto rw = ctx.GetObjectFromHandle<Kernel::KTransferMemory>(ctx.GetCopyHandle(0));
        auto ro = ctx.GetObjectFromHandle<Kernel::KTransferMemory>(ctx.GetCopyHandle(1));
        if (rw.IsNotNull() && ro.IsNotNull() && ro->GetSize() >= 0x2000) {
            m_syncpt_memory = &ro->GetOwner()->GetMemory();
            m_syncpt_rw = GetInteger(rw->GetSourceAddress());
            m_syncpt_ro = GetInteger(ro->GetSourceAddress());
            m_syncpt_count = max_syncpoints;
            auto& memory = *m_syncpt_memory;
            memory.Write32(m_syncpt_ro + 0x00, 1);
            memory.Write32(m_syncpt_ro + 0x04, 0);
            memory.Write32(m_syncpt_ro + 0x08, max_syncpoints);
            memory.Write32(m_syncpt_ro + 0x0c, SyncptValuesOffset);
            memory.Write32(m_syncpt_ro + 0x10, SyncptRwSummaryOffset);
            memory.Write32(m_syncpt_ro + 0x14, SyncptRoSummaryOffset);
            memory.Write32(m_syncpt_ro + 0x18, SyncptRwBitsOffset);
            memory.Write32(m_syncpt_ro + 0x1c, SyncptRoBitsOffset);
            UpdateSyncptValues();
            system.Host1x().GetSyncpointManager().SetGuestMirror(
                [memory = m_syncpt_memory, values = m_syncpt_ro + SyncptValuesOffset,
                 count = std::min(m_syncpt_count, HostSyncpoints)](u32 id, u32 value) {
                    if (id < count) {
                        memory->Write64(values + u64{id} * 8, value);
                    }
                });
            if (!m_syncpt_poll) {
                m_syncpt_poll = Core::Timing::CreateEvent(
                    "nx2:gsv:SyncptPoll",
                    [this](s64, std::chrono::nanoseconds) -> std::optional<std::chrono::nanoseconds> {
                        PollSyncpts();
                        return std::nullopt;
                    });
                system.CoreTiming().ScheduleLoopingEvent(SyncptPollInterval, SyncptPollInterval,
                                                         m_syncpt_poll);
            }
        } else {
            LOG_ERROR(Service, "nx2:gsv TIPC 204: missing syncpt transfer memory");
        }

        if (m_syncpt_events[0] == nullptr) {
            m_syncpt_events[0] = m_context.CreateEvent("nx2:gsv:SyncptRequest");
            m_syncpt_events[1] = m_context.CreateEvent("nx2:gsv:SyncptNotify");
        }
        IPC::ResponseBuilder rb{ctx, 2, 2, 0};
        rb.Push(ResultSuccess);
        rb.PushCopyObjects(ctx, *m_syncpt_events[0]);
        rb.PushCopyObjects(ctx, m_syncpt_events[1]->GetReadableEvent());
    }

    bool UpdateSyncptValues() {
        auto& manager = system.Host1x().GetSyncpointManager();
        bool changed = false;
        manager.WithGuestValuesStable([&] {
            for (u32 id = 0; id < std::min(m_syncpt_count, HostSyncpoints); ++id) {
                const u64 value = manager.GetGuestSyncpointValue(id);
                const u64 address = m_syncpt_ro + SyncptValuesOffset + id * 8;
                if (m_syncpt_memory->Read64(address) != value) {
                    m_syncpt_memory->Write64(address, value);
                    changed = true;
                }
            }
        });
        return changed;
    }

    void PollSyncpts() {
        if (m_syncpt_memory == nullptr) {
            return;
        }
        if (Core::Det::GpuGateArmed() && !Core::Det::HostRequestsUnresolved()) {
            Core::Det::GpuWindow(system, "nx2-syncpt-poll");
        }
        UpdateSyncptValues();
        bool acked = false;
        const u32 words = (m_syncpt_count + 63) / 64;
        for (u32 w = 0; w < words; ++w) {
            const u64 rw_bits = m_syncpt_memory->Read64(m_syncpt_rw + SyncptRwBitsOffset + w * 8);
            const u64 ro_address = m_syncpt_ro + SyncptRoBitsOffset + w * 8;
            if (m_syncpt_memory->Read64(ro_address) != rw_bits) {
                m_syncpt_memory->Write64(ro_address, rw_bits);
                acked = true;
            }
        }
        m_syncpt_memory->Write64(m_syncpt_ro + SyncptRoSummaryOffset,
                                 m_syncpt_memory->Read64(m_syncpt_rw + SyncptRwSummaryOffset));
        if (acked) {
            m_syncpt_events[1]->Signal(system.Kernel());
        }
    }

    void CalculateRequirements(HLERequestContext& ctx) {
        const auto* w = ctx.CommandBuffer();
        auto layout = Nx2CalculateImageLayout(w + 2);
        layout.alignment = 0x1000;
        LOG_DEBUG(Service, "nx2:gsv 1510 kind={} {}x{} block={} pitch={:#x} format={} -> size={:#x} align={:#x}",
                  w[3], layout.width, layout.height, layout.block_height_log2, layout.pitch, w[8],
                  layout.size, layout.alignment);
        TipcReplyWords(ctx, {static_cast<u32>(layout.size), static_cast<u32>(layout.size >> 32),
                             static_cast<u32>(layout.alignment),
                             static_cast<u32>(layout.alignment >> 32)});
    }

    void CalculateDecoderImagePoolBuffer(HLERequestContext& ctx) {
        const auto* w = ctx.CommandBuffer();
        const auto layout = Nx2CalculateDecoderImageLayout(w + 2);
        const u32 count = std::max<u32>(w[18], 1);
        const u64 size = layout.size * count;
        const u64 alignment = 64 * 128;
        LOG_INFO(Service, "nx2:gsv 991 decoder image pool code={} {}x{} count={} -> size={:#x}",
                 layout.code, layout.width, layout.height, count, size);
        TipcReplyWords(ctx, {static_cast<u32>(size), static_cast<u32>(size >> 32),
                             static_cast<u32>(alignment), static_cast<u32>(alignment >> 32)});
    }

    void CalculateNativeImageSize(HLERequestContext& ctx) {
        const auto* w = ctx.CommandBuffer();
        const u64 size = Nx2CalculateImageLayout(w + 2).size * std::max<u32>(w[18], 1);
        LOG_DEBUG(Service, "nx2:gsv 435 count={} -> size={:#x}", w[18], size);
        TipcReplyWords(ctx, {static_cast<u32>(size), static_cast<u32>(size >> 32)});
    }

    static u64 Pair(const u32* w, size_t i) {
        return u64{w[i]} | (u64{w[i + 1]} << 32);
    }

    void CreateNativeMemory(HLERequestContext& ctx) {
        const auto* w = ctx.CommandBuffer();
        const u64 size = Pair(w, 3);
        std::scoped_lock lk{m_objects->mutex};
        const u32 id = m_objects->next_memory++;
        m_objects->memories[id] = {size, 0};
        LOG_INFO(Service, "nx2:gsv 111 CreateNativeMemory mode={} size={:#x} -> id {}", w[2] & 0xFF,
                 size, id);
        TipcReplyWords(ctx, {id});
    }

    void DestroyNativeMemory(HLERequestContext& ctx) {
        const u32 id = ctx.CommandBuffer()[2];
        std::vector<std::optional<std::pair<u64, u64>>> unmaps;
        {
            std::scoped_lock lk{m_objects->mutex};
            for (auto& [image_id, image] : m_objects->images) {
                if (image.memory == id && image.mapped_here) {
                    unmaps.push_back(TakeDecoderMapping(image));
                }
            }
            m_objects->memories.erase(id);
        }
        for (const auto& range : unmaps) {
            DropDecoderMapping(range);
        }
        LOG_DEBUG(Service, "nx2:gsv 112 DestroyNativeMemory id {}", id);
        TipcReplyWords(ctx, {});
    }

    void BindNativeMemory(HLERequestContext& ctx) {
        const auto* w = ctx.CommandBuffer();
        BindMemory(w[2], Pair(w, 3), Pair(w, 5), "114");
        TipcReplyWords(ctx, {});
    }

    void BindNativeGpuMemory(HLERequestContext& ctx) {
        const auto* w = ctx.CommandBuffer();
        LOG_DEBUG(Service, "nx2:gsv 423 parent={} offset={:#x}", w[7], Pair(w, 8));
        BindMemory(w[2], Pair(w, 3), Pair(w, 5), "423");
        TipcReplyWords(ctx, {});
    }

    void BindMemory(u32 id, u64 address, u64 size, const char* command) {
        std::scoped_lock lk{m_objects->mutex};
        auto& memory = m_objects->memories[id];
        memory.address = address;
        if (memory.size == 0) {
            memory.size = size;
        }
        LOG_INFO(Service, "nx2:gsv {} bind native memory {} at {:#x}+{:#x}", command, id, address,
                 size);
    }

    void CreateNativeImage(HLERequestContext& ctx) {
        const auto* w = ctx.CommandBuffer();
        std::scoped_lock lk{m_objects->mutex};
        const u32 id = m_objects->next_image;
        auto& image = m_objects->images[id];
        image.count = std::max<u32>(w[18], 1);
        m_objects->next_image += image.count;
        image.memory = w[19];
        std::copy_n(w + 2, image.preference.size(), image.preference.begin());
        image.size = Nx2CalculateImageLayout(w + 2).size;
        LOG_INFO(Service, "nx2:gsv 429 CreateNativeImage memory={} count={} size={:#x} -> id {}",
                 w[19], w[18], image.size, id);
        TipcReplyWords(ctx, {id});
    }

    void CalculateChatImagePoolSize(HLERequestContext& ctx) {
        const auto* w = ctx.CommandBuffer();
        const auto layout = Nx2CalculateImageLayout(w + 2);
        const u64 size = layout.size * std::max<u32>(w[18], 1);
        LOG_DEBUG(Service, "nx2:gsv 1291 {}x{} count={} -> size={:#x}", layout.width,
                  layout.height, w[18], size);
        TipcReplyWords(ctx, {static_cast<u32>(size), static_cast<u32>(size >> 32),
                             static_cast<u32>(layout.alignment),
                             static_cast<u32>(layout.alignment >> 32)});
    }

    void QueryNativeImage(HLERequestContext& ctx) {
        const u32 handle = ctx.CommandBuffer()[2];
        if (QueryDecoderImage(ctx, handle)) {
            return;
        }
        std::array<u32, 16> preference{};
        u64 image_offset = 0;
        u64 memory_address = 0;
        {
            std::scoped_lock lk{m_objects->mutex};
            auto it = m_objects->images.upper_bound(handle);
            if (it != m_objects->images.begin()) {
                --it;
                if (handle - it->first < it->second.count) {
                    preference = it->second.preference;
                    image_offset = (handle - it->first) * it->second.size;
                    if (const auto memory = m_objects->memories.find(it->second.memory);
                        memory != m_objects->memories.end()) {
                        memory_address = memory->second.address;
                    }
                }
            }
        }
        const auto layout = Nx2CalculateImageLayout(preference.data());
        const u64 gpu_address = ctx.GetCommand() == 426 ? memory_address + image_offset : 0;
        std::array<u32, 37> words{};
        words[0] = static_cast<u32>(gpu_address);
        words[1] = static_cast<u32>(gpu_address >> 32);
        words[2] = static_cast<u32>(image_offset);
        words[3] = static_cast<u32>(image_offset >> 32);
        u32* const desc = words.data() + 4;
        desc[0] = 1;
        desc[1] = preference[1];
        desc[2] = preference[2];
        desc[4] = layout.block_height_log2;
        desc[5] = static_cast<u32>(layout.pitch / 64);
        desc[8] = 1;
        desc[9] = 1;
        desc[11] = static_cast<u32>(layout.size);
        LOG_WARNING(Service, "(STUBBED) nx2:gsv {} handle={} {}x{} size={:#x} gpu={:#x}",
                    ctx.GetCommand(), handle, layout.width, layout.height, layout.size,
                    gpu_address);
        IPC::ResponseBuilder rb{ctx, static_cast<u32>(2 + words.size())};
        rb.PushRaw<u32>(ResultSuccess.raw);
        for (const u32 w : words) {
            rb.Push<u32>(w);
        }
    }

    bool QueryDecoderImage(HLERequestContext& ctx, u32 handle) {
        const bool map = ctx.GetCommand() == 426;
        u64 address{};
        u64 size{};
        u64 offset{};
        u32 dimensions{};
        bool register_mapping = false;
        {
            std::scoped_lock lk{m_objects->mutex};
            const auto image = m_objects->images.find(handle);
            if (image == m_objects->images.end() || !image->second.decoder) {
                return false;
            }
            const auto memory = m_objects->memories.find(image->second.memory);
            if (memory == m_objects->memories.end() || memory->second.address == 0) {
                return false;
            }
            image->second.gpu_read = true;
            offset = image->second.offset;
            size = image->second.size;
            dimensions = image->second.preference[2];
            if (map) {
                address = memory->second.address + offset;
                register_mapping = image->second.gpu_maps++ == 0 &&
                                   !Nvidia::Devices::Nx2GpuMemoryRegistry::Get().DeviceAddressOf(address);
                image->second.mapped_here |= register_mapping;
            }
        }
        if (register_mapping) {
            Nvidia::Devices::Nx2GpuMemoryRegistry::Get().Register(address, size);
        }
        LOG_INFO(Service, "nx2:gsv {} decoder image {} at {:#x}+{:#x}{}", ctx.GetCommand(), handle,
                 address, size, register_mapping ? ", mapped for the GPU" : "");
        std::array<u32, 37> words{};
        if (map) {
            const u64 last = address + size - 1;
            words[0] = static_cast<u32>(address);
            words[1] = static_cast<u32>(address >> 32);
            words[2] = static_cast<u32>(last);
            words[3] = static_cast<u32>(last >> 32);
        }
        u32* const desc = words.data() + 4;
        desc[0] = 1;
        desc[2] = dimensions;
        desc[8] = 0x01000001;
        desc[9] = 1;
        desc[10] = map ? 0 : static_cast<u32>(offset);
        desc[11] = static_cast<u32>(size);
        IPC::ResponseBuilder rb{ctx, static_cast<u32>(2 + words.size())};
        rb.PushRaw<u32>(ResultSuccess.raw);
        for (const u32 w : words) {
            rb.Push<u32>(w);
        }
        return true;
    }

    void UnmapNativeImage(HLERequestContext& ctx) {
        const auto* w = ctx.CommandBuffer();
        const u32 handle = w[2];
        std::optional<std::pair<u64, u64>> unmap;
        {
            std::scoped_lock lk{m_objects->mutex};
            if (const auto image = m_objects->images.find(handle);
                image != m_objects->images.end() && image->second.gpu_maps != 0 &&
                --image->second.gpu_maps == 0) {
                unmap = TakeDecoderMapping(image->second);
            }
        }
        LOG_DEBUG(Service, "nx2:gsv 427 image {} [{:#x}, {:#x}]", handle, Pair(w, 4), Pair(w, 6));
        DropDecoderMapping(unmap);
        TipcReplyWords(ctx, {});
    }

    std::optional<std::pair<u64, u64>> TakeDecoderMapping(Nx2NativeObjects::Image& image) {
        image.gpu_maps = 0;
        if (!std::exchange(image.mapped_here, false)) {
            return std::nullopt;
        }
        const auto memory = m_objects->memories.find(image.memory);
        if (memory == m_objects->memories.end() || memory->second.address == 0) {
            return std::nullopt;
        }
        return std::pair{memory->second.address + image.offset, image.size};
    }

    static void DropDecoderMapping(const std::optional<std::pair<u64, u64>>& range) {
        if (range) {
            auto& registry = Nvidia::Devices::Nx2GpuMemoryRegistry::Get();
            registry.Unmap(range->first, range->second);
            registry.ReleaseBacking(range->first, range->second);
        }
    }

    void CreateDecoderImage(HLERequestContext& ctx) {
        const auto* w = ctx.CommandBuffer();
        const u32 count = std::max<u32>(w[18], 1);
        const auto layout = Nx2CalculateDecoderImageLayout(w + 2);
        std::scoped_lock lk{m_objects->mutex};
        const u32 first = m_objects->next_image;
        m_objects->next_image += count;
        for (u32 i = 0; i < count; ++i) {
            auto& image = m_objects->images[first + i];
            image.memory = w[19];
            std::copy_n(w + 2, image.preference.size(), image.preference.begin());
            image.size = layout.size;
            image.offset = layout.size * i;
            image.decoder = true;
        }
        LOG_INFO(Service, "nx2:gsv 911 decoder images {}..{} code={} {}x{} in memory {}", first,
                 first + count - 1, layout.code, layout.width, layout.height, w[19]);
        TipcReplyWords(ctx, {first});
    }

    void GetCpuImageDescriptor(HLERequestContext& ctx) {
        using Tegra::Host1x::Nx2PictureFormat;
        const u32 id = ctx.CommandBuffer()[2];
        std::array<u32, 32> words{};
        {
            std::scoped_lock lk{m_objects->mutex};
            const auto image = m_objects->images.find(id);
            if (image != m_objects->images.end() && image->second.decoder) {
                const auto layout = Nx2CalculateDecoderImageLayout(image->second.preference.data());
                const u64 offset = image->second.offset;
                words[0] = layout.format == Nx2PictureFormat::Nv12    ? 0xa
                           : layout.format == Nx2PictureFormat::Bgra8 ? 0x9
                                                                      : 0x8;
                words[2] = static_cast<u32>(offset);
                words[4] = static_cast<u32>(layout.pitch);
                if (layout.format == Nx2PictureFormat::Nv12) {
                    words[6] = static_cast<u32>(offset + layout.chroma_offset);
                    words[8] = static_cast<u32>(layout.pitch);
                }
            }
        }
        if (Nx2FirstVideoCommand("nx2:gsv", 961) || words[0] == 0) {
            LOG_INFO(Service, "nx2:gsv 961 image {} -> kind {:#x} offset {:#x} pitch {:#x}", id,
                     words[0], words[2], words[4]);
        }
        TipcReplyWords(ctx, words);
    }

    void DestroyNativeImage(HLERequestContext& ctx) {
        const u32 id = ctx.CommandBuffer()[2];
        std::optional<std::pair<u64, u64>> unmap;
        {
            std::scoped_lock lk{m_objects->mutex};
            if (const auto image = m_objects->images.find(id); image != m_objects->images.end()) {
                unmap = TakeDecoderMapping(image->second);
                m_objects->images.erase(image);
            }
        }
        DropDecoderMapping(unmap);
        TipcReplyWords(ctx, {});
    }

    void ConfigureWindowImagePool(HLERequestContext& ctx) {
        const u32 id = ctx.CommandBuffer()[2];
        const bool create = ctx.GetCommand() == 315;
        std::scoped_lock lk{m_objects->mutex};
        if (auto it = m_objects->images.find(id); it != m_objects->images.end()) {
            it->second.window_pool = create;
        }
        LOG_INFO(Service, "nx2:gsv {} window image pool image {}", ctx.GetCommand(), id);
        TipcReplyWords(ctx, {});
    }

    bool CaptureSaveState(SaveStateBlob& out) override {
        using State = Core::SaveState::ServiceBlobs::Nx2GsvState;
        State state{};
        {
            std::scoped_lock lk{m_objects->mutex};
            state.next_memory = m_objects->next_memory;
            state.next_image = m_objects->next_image;
            for (const auto& [id, memory] : m_objects->memories) {
                state.memories.push_back({id, 0, memory.size, memory.address});
            }
            for (const auto& [id, image] : m_objects->images) {
                if (image.gpu_maps != 0 || image.mapped_here) {
                    out.refusal = fmt::format(
                        "native image {} has an outstanding decoder GPU mapping", id);
                    return false;
                }
                state.images.push_back({id, image.memory, image.preference, image.size,
                                        image.offset, image.count,
                                        static_cast<u8>(image.window_pool),
                                        static_cast<u8>(image.decoder),
                                        static_cast<u8>(image.gpu_read), 0});
            }
        }
        if (state.memories.empty() && state.images.empty() && state.next_memory == 1 &&
            state.next_image == 1) {
            return false;
        }
        auto ar = Common::SaveState::Archive::ForWrite();
        if (!state.Serialize(ar)) {
            return false;
        }
        out.kind = Core::SaveState::ServiceBlobs::KindNx2Gsv;
        out.data = ar.TakeBuffer();
        return true;
    }

    bool RestoreSaveState(const SaveStateBlob& blob) override {
        using State = Core::SaveState::ServiceBlobs::Nx2GsvState;
        if (blob.kind != Core::SaveState::ServiceBlobs::KindNx2Gsv) {
            return false;
        }
        State state{};
        auto ar = Common::SaveState::Archive::ForRead(blob.data);
        if (!state.Serialize(ar) || ar.Remaining() != 0) {
            return false;
        }
        std::string why;
        if (!state.CheckLayout(why)) {
            LOG_ERROR(Service, "nx2:gsv save state: {}", why);
            return false;
        }
        std::scoped_lock lk{m_objects->mutex};
        if (!m_objects->memories.empty() || !m_objects->images.empty()) {
            LOG_ERROR(Service, "nx2:gsv save state: the session already holds native objects");
            return false;
        }
        for (const auto& saved : state.memories) {
            m_objects->memories[saved.id] = {saved.size, saved.address};
        }
        for (const auto& saved : state.images) {
            auto& image = m_objects->images[saved.id];
            image.memory = saved.memory;
            image.preference = saved.preference;
            image.size = saved.size;
            image.offset = saved.offset;
            image.count = saved.count;
            image.window_pool = saved.window_pool != 0;
            image.decoder = saved.decoder != 0;
            image.gpu_read = saved.gpu_read != 0;
        }
        m_objects->next_memory = state.next_memory;
        m_objects->next_image = state.next_image;
        LOG_INFO(Service, "nx2:gsv save state: {} native memories, {} native images restored",
                 state.memories.size(), state.images.size());
        return true;
    }

    void OpenViSession(HLERequestContext& ctx) {
        const auto* cmd_buf = ctx.CommandBuffer();
        const size_t data = TipcDataOffset(cmd_buf);
        LOG_WARNING(Service, "(STUBBED) nx2:gsv TIPC 305 arg={:#x}, returning a nx2:vi2 session",
                    u64{cmd_buf[data]} | (u64{cmd_buf[data + 1]} << 32));
        ReturnRawSession(system, ctx, std::make_shared<INx2Vi2Session>(system, m_objects));
    }

    void OpenGpuSession(HLERequestContext& ctx) {
        const auto* cmd_buf = ctx.CommandBuffer();
        const size_t data = TipcDataOffset(cmd_buf);
        LOG_WARNING(Service, "(STUBBED) nx2:gsv TIPC 497 arg={:#x}, returning a nx2:gpu session",
                    u64{cmd_buf[data]} | (u64{cmd_buf[data + 1]} << 32));
        ReturnRawSession(system, ctx, std::make_shared<INx2GpuSession>(system));
    }

    void OpenNvsrvSession(HLERequestContext& ctx) {
        LOG_WARNING(Service, "(STUBBED) nx2:gsv TIPC 1402, returning an nvdrv-backed nx2:nvsrv session");
        auto module = system.ServiceManager().GetService<Nvidia::NVDRV>("nvdrv", true)->GetModule();
        auto nvsrv = std::make_shared<Nvidia::NVDRV>(system, module, "nx2:nvsrv");
        nvsrv->InitializeForProcess(ctx.GetThread().GetOwnerProcess());
        ReturnRawSession(system, ctx, std::move(nvsrv));
    }

    static constexpr std::chrono::nanoseconds SyncptPollInterval{std::chrono::microseconds{500}};

    std::shared_ptr<Nx2NativeObjects> m_objects{std::make_shared<Nx2NativeObjects>()};
    KernelHelpers::ServiceContext m_context;
    std::array<Kernel::KEvent*, 2> m_syncpt_events{};
    Core::Memory::Memory* m_syncpt_memory{};
    u64 m_syncpt_rw{};
    u64 m_syncpt_ro{};
    u32 m_syncpt_count{};
    std::shared_ptr<Core::Timing::EventType> m_syncpt_poll;
};

}
