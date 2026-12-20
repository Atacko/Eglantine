// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <array>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "audio_core/common/common.h"
#include "audio_core/device/audio_buffer.h"
#include "audio_core/device/audio_buffers.h"
#include "common/logging.h"
#include "core/core.h"
#include "core/hle/kernel/k_client_session.h"
#include "core/hle/kernel/k_handle_table.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/kernel/k_server_session.h"
#include "core/hle/kernel/k_session.h"
#include "core/hle/kernel/kernel.h"
#include "core/memory.h"
#include "core/hle/service/hle_ipc.h"
#include "core/hle/service/nvdrv/core/container.h"
#include "core/hle/service/nvdrv/core/syncpoint_manager.h"
#include "core/hle/service/nvdrv/devices/nvdevice.h"
#include "core/hle/service/nvdrv/nvdrv.h"
#include "core/hle/service/nvdrv/nvdrv_interface.h"
#include "core/hle/service/sm/sm.h"
#include "core/savestate/service_inventory.h"
#include "core/savestate/service_state.h"
#include "core/savestate/service_state_blobs.h"
#include "video_core/host1x/host1x.h"
#include "video_core/host1x/nx2_video_decoder.h"
#include "video_core/nx2.h"

namespace Core::SaveState::ServiceState {

namespace {

using Common::SaveState::Archive;
using NvSyncpoints = Service::Nvidia::NvCore::SyncpointManager;

constexpr std::size_t NumSyncpoints = NvSyncpoints::NumSyncpoints;
static_assert(NumSyncpoints == Tegra::Host1x::SyncpointManager::NUM_MAX_SYNCPOINTS);

struct SavedBlob {
    u32 handle = 0;
    u32 object_id = 0;
    std::string handler_name;
    u32 kind = 0;
    std::vector<u8> data;
};

struct SavedChannelSyncpoint {
    s32 fd;
    u32 syncpoint;
};

struct Snapshot {
    std::vector<SavedChannelSyncpoint> channel_syncpoints;
    std::array<u32, NumSyncpoints> guest_values{};
    std::array<u32, NumSyncpoints> host_values{};
    std::array<NvSyncpoints::SavedSyncpoint, NumSyncpoints> nvdrv_table{};
    std::vector<SavedBlob> blobs;
};

struct Validated {
    std::unordered_map<std::string, u32> timing_events;
    u64 vi2_releases = 0;
};
std::mutex g_validated_mutex;
std::optional<Validated> g_validated;
std::vector<Service::SessionRequestHandlerPtr> g_pending_finish;

Result Serialize(Archive& ar, Snapshot& snapshot) {
    for (auto& value : snapshot.guest_values) {
        ar.Do(value);
    }
    for (auto& value : snapshot.host_values) {
        ar.Do(value);
    }
    for (auto& entry : snapshot.nvdrv_table) {
        ar.Do(entry);
    }
    ar.Do(snapshot.channel_syncpoints);
    u32 count = static_cast<u32>(snapshot.blobs.size());
    ar.Do(count);
    if (!ar.Ok()) {
        return Result::Corrupt;
    }
    if (ar.IsReading()) {
        if (count > ar.Remaining() / 28) {
            ar.Fail("SVST blob count exceeds the remaining data");
            return Result::Corrupt;
        }
        snapshot.blobs.resize(count);
    }
    for (auto& blob : snapshot.blobs) {
        ar.Do(blob.handle);
        ar.Do(blob.object_id);
        ar.Do(blob.handler_name);
        ar.Do(blob.kind);
        ar.Do(blob.data);
    }
    return ar.Ok() ? Result::Success : Result::Corrupt;
}

std::shared_ptr<Service::Nvidia::Module> FindNvdrvModule(Core::System& system) {
    auto nvdrv = system.ServiceManager().GetService<Service::Nvidia::NVDRV>("nvdrv", false);
    return nvdrv ? nvdrv->GetModule() : nullptr;
}

NvSyncpoints* FindNvdrvSyncpoints(Core::System& system) {
    auto module = FindNvdrvModule(system);
    return module ? &module->GetContainer().GetSyncpointManager() : nullptr;
}

std::vector<SavedChannelSyncpoint> CaptureChannelSyncpoints(Service::Nvidia::Module& module) {
    std::vector<SavedChannelSyncpoint> out;
    module.ForEachOpenFile([&](s32 fd, Service::Nvidia::Devices::nvdevice& device) {
        if (const auto id = device.GetChannelSyncpoint()) {
            out.push_back(SavedChannelSyncpoint{fd, *id});
        }
    });
    std::sort(out.begin(), out.end(),
              [](const auto& a, const auto& b) { return a.fd < b.fd; });
    return out;
}

bool IsSavedChannelSyncpointValid(const Snapshot& snapshot, const SavedChannelSyncpoint& channel) {
    return channel.syncpoint < NumSyncpoints &&
           snapshot.nvdrv_table[channel.syncpoint].reserved != 0;
}

bool CheckChannels(const Snapshot& snapshot, Service::Nvidia::Module& module,
                   std::unordered_set<u32>& fresh_ids) {
    const auto now = CaptureChannelSyncpoints(module);
    if (now.size() != snapshot.channel_syncpoints.size()) {
        LOG_ERROR(Core, "Save state: SVST {} GPU channels are open on this boot, {} in the save",
                  now.size(), snapshot.channel_syncpoints.size());
        return false;
    }
    for (std::size_t i = 0; i < now.size(); ++i) {
        if (now[i].fd != snapshot.channel_syncpoints[i].fd ||
            !IsSavedChannelSyncpointValid(snapshot, snapshot.channel_syncpoints[i])) {
            LOG_ERROR(Core,
                      "Save state: SVST GPU channel fd {} (syncpoint {}) doesn't match the save's "
                      "fd {} (syncpoint {})",
                      now[i].fd, now[i].syncpoint, snapshot.channel_syncpoints[i].fd,
                      snapshot.channel_syncpoints[i].syncpoint);
            return false;
        }
        fresh_ids.insert(now[i].syncpoint);
    }
    return true;
}

Service::SessionRequestHandlerPtr FindHandler(Core::System& system, u32 handle, u32 object_id,
                                              bool& is_domain_out) {
    auto* process = system.ApplicationProcess();
    auto& kernel = system.Kernel();
    auto session = process->GetHandleTable().GetObject<Kernel::KClientSession>(kernel, handle);
    if (session.IsNull()) {
        return nullptr;
    }
    auto* parent = session->GetParent();
    if (parent == nullptr) {
        return nullptr;
    }
    auto mgr = kernel.FindSessionRequestManager(&parent->GetServerSession());
    if (!mgr) {
        return nullptr;
    }
    is_domain_out = mgr->IsDomain();
    if (object_id == 0) {
        if (!mgr->HasSessionHandler()) {
            return nullptr;
        }
        return mgr->SessionHandler().shared_from_this();
    }
    if (!mgr->IsDomain() || object_id > mgr->DomainHandlerCount()) {
        return nullptr;
    }
    return mgr->DomainHandler(object_id - 1).lock();
}

bool ValidateAudioOutLayout(Archive& ar, u32 version) {
    u8 started = 0;
    f32 volume = 1.0f;
    ar.Do(started);
    ar.Do(volume);
    std::array<AudioCore::AudioBuffer, AudioCore::BufferCount> buffers{};
    ar.DoBytes(buffers.data(), sizeof(buffers));
    s32 index[3]{};
    s32 count[3]{};
    u32 append_limit = 0;
    ar.Do(index[0]);
    ar.Do(count[0]);
    ar.Do(index[1]);
    ar.Do(count[1]);
    ar.Do(index[2]);
    ar.Do(count[2]);
    ar.Do(append_limit);
    u64 played = 0;
    ar.Do(played);
    f32 device_volume = -1.0f;
    if (version >= 3) {
        ar.Do(device_volume);
    }
    u8 event_signaled = 0;
    if (version >= 4) {
        ar.Do(event_signaled);
    }
    if (!ar.Ok()) {
        return false;
    }
    if (!AudioCore::ValidateAudioBufferRingState(buffers, index[0], count[0], index[1], count[1],
                                                   index[2], count[2], append_limit,
                                                   static_cast<u32>(AudioCore::BufferCount), ar)) {
        return false;
    }
    if (ar.Remaining() != 0) {
        ar.Fail("audio out data has trailing bytes");
        return false;
    }
    return true;
}

bool BlobKindMatchesHandler(u32 kind, std::string_view name) {
    switch (kind) {
    case ServiceBlobs::KindNx2Vi2:
        return name == "nx2:vi2";
    case ServiceBlobs::KindNx2Gpu:
        return name == "nx2:gpu";
    case ServiceBlobs::KindNx2Syncpt:
        return name == "nx2:syncpt";
    case ServiceBlobs::KindAudioOut:
        return name == "IAudioOut";
    case ServiceBlobs::KindNx2Gsv:
        return name == "nx2:gsv";
    case ServiceBlobs::KindAudioDevice:
        return name == "IAudioDevice";
    case ServiceBlobs::KindNx2Video:
        return name == "nx2:vdecsvc" || name == "nx2:vdec" || name == "nx2:vdec2";
    case ServiceBlobs::KindAudioRenderer:
        return name == "IAudioRenderer";
    default:
        return false;
    }
}

bool ValidateBlob(const Snapshot& snapshot, const SavedBlob& blob, Validated& out) {
    switch (blob.kind) {
    case ServiceBlobs::KindNx2Vi2: {
        ServiceBlobs::Nx2Vi2State state{};
        auto ar = Archive::ForRead(blob.data);
        if (!state.Serialize(ar) || ar.Remaining() != 0) {
            LOG_ERROR(Core, "Save state: SVST nx2:vi2 blob for handle {:#x} is damaged: {}",
                      blob.handle, ar.Error());
            return false;
        }
        if (state.release_syncpoint != ~0U) {
            if (state.release_syncpoint >= NumSyncpoints ||
                snapshot.nvdrv_table[state.release_syncpoint].reserved == 0) {
                LOG_ERROR(Core,
                          "Save state: SVST nx2:vi2 release syncpoint {} is not in the saved "
                          "nvdrv allocation table",
                          state.release_syncpoint);
                return false;
            }
            const u32 ahead = state.release_value - snapshot.guest_values[state.release_syncpoint];
            if (ahead >= 0x80000000U) {
                LOG_ERROR(Core,
                          "Save state: SVST nx2:vi2 release target {} is behind syncpoint {} ({})",
                          state.release_value, state.release_syncpoint,
                          snapshot.guest_values[state.release_syncpoint]);
                return false;
            }
            ++out.timing_events[std::string{ServiceBlobs::Nx2Vi2State::ReleaseEventName}];
            out.vi2_releases += ahead;
        }
        return true;
    }
    case ServiceBlobs::KindNx2Syncpt: {
        ServiceBlobs::Nx2SyncptState state{};
        auto ar = Archive::ForRead(blob.data);
        if (!state.Serialize(ar) || ar.Remaining() != 0) {
            LOG_ERROR(Core, "Save state: SVST nx2:syncpt blob for handle {:#x} is damaged: {}",
                      blob.handle, ar.Error());
            return false;
        }
        std::unordered_set<u32> slots;
        for (const auto& request : state.pending) {
            if (request.syncpoint >= NumSyncpoints) {
                LOG_ERROR(Core, "Save state: SVST nx2:syncpt slot {:#x} waits on syncpoint {}",
                          request.slot, request.syncpoint);
                return false;
            }
            if (!slots.insert(request.slot).second) {
                LOG_ERROR(Core, "Save state: SVST nx2:syncpt slot {:#x} appears more than once",
                          request.slot);
                return false;
            }
        }
        return true;
    }
    case ServiceBlobs::KindNx2Gsv: {
        ServiceBlobs::Nx2GsvState state{};
        auto ar = Archive::ForRead(blob.data);
        if (!state.Serialize(ar) || ar.Remaining() != 0) {
            LOG_ERROR(Core, "Save state: SVST nx2:gsv blob for handle {:#x} is damaged: {}",
                      blob.handle, ar.Error());
            return false;
        }
        std::string why;
        if (!state.CheckLayout(why)) {
            LOG_ERROR(Core, "Save state: SVST nx2:gsv blob for handle {:#x}: {}", blob.handle,
                      why);
            return false;
        }
        return true;
    }
    case ServiceBlobs::KindAudioOut: {
        auto ar = Archive::ForRead(blob.data);
        u32 version = 0;
        ar.Do(version);
        if (!ar.Ok() || version < 2 || version > ServiceBlobs::AudioOutVersion) {
            LOG_ERROR(Core, "Save state: SVST IAudioOut blob for handle {:#x} is damaged",
                      blob.handle);
            return false;
        }
        if (!ValidateAudioOutLayout(ar, version)) {
            LOG_ERROR(Core, "Save state: SVST IAudioOut blob for handle {:#x} is damaged: {}",
                      blob.handle, ar.Error());
            return false;
        }
        return true;
    }
    case ServiceBlobs::KindNx2Video: {
        ServiceBlobs::Nx2VideoState state{};
        auto ar = Archive::ForRead(blob.data);
        if (!state.Serialize(ar) || ar.Remaining() != 0) {
            LOG_ERROR(Core, "Save state: SVST nx2:vdecsvc blob for handle {:#x} is damaged: {}",
                      blob.handle, ar.Error());
            return false;
        }
        if (!state.codec.empty() && !Tegra::Host1x::CanDetectVideoKeyframe(state.codec)) {
            LOG_ERROR(Core,
                      "Save state: SVST nx2:vdecsvc codec \"{}\" cannot restart at a keyframe",
                      state.codec);
            return false;
        }
        if (state.syncpoint != ~0U && (state.syncpoint >= NumSyncpoints ||
                                       snapshot.nvdrv_table[state.syncpoint].reserved == 0)) {
            LOG_ERROR(Core, "Save state: SVST nx2:vdecsvc syncpoint {} is not in the saved nvdrv "
                            "allocation table",
                      state.syncpoint);
            return false;
        }
        return true;
    }
    case ServiceBlobs::KindAudioDevice: {
        ServiceBlobs::AudioDeviceState state{};
        auto ar = Archive::ForRead(blob.data);
        if (!state.Serialize(ar) || ar.Remaining() != 0) {
            LOG_ERROR(Core, "Save state: SVST IAudioDevice blob for handle {:#x} is damaged: {}",
                      blob.handle, ar.Error());
            return false;
        }
        return true;
    }
    case ServiceBlobs::KindAudioRenderer: {
        ServiceBlobs::AudioRendererState state{};
        auto ar = Archive::ForRead(blob.data);
        if (!state.Serialize(ar) || ar.Remaining() != 0) {
            LOG_ERROR(Core, "Save state: SVST IAudioRenderer blob for handle {:#x} is damaged: {}",
                      blob.handle, ar.Error());
            return false;
        }
        if (state.version >= 2) {
            const u64 expected_infos = u64{state.voice_count} * state.info_size;
            const u64 expected_states = u64{state.voice_count} * state.state_size;
            if (state.infos.size() != expected_infos ||
                state.cpu_states.size() != expected_states ||
                state.dsp_states.size() != expected_states) {
                LOG_ERROR(Core,
                          "Save state: SVST IAudioRenderer blob for handle {:#x} has mismatched "
                          "voice sizes",
                          blob.handle);
                return false;
            }
        }
        return true;
    }
    case ServiceBlobs::KindNx2Gpu: {
        ServiceBlobs::Nx2GpuState state{};
        auto ar = Archive::ForRead(blob.data);
        if (!state.Serialize(ar) || ar.Remaining() != 0) {
            LOG_ERROR(Core, "Save state: SVST nx2:gpu blob for handle {:#x} is damaged: {}",
                      blob.handle, ar.Error());
            return false;
        }
        const ServiceBlobs::Nx2GpuState::Limits limits{
            Core::Memory::YUZU_PAGESIZE, Tegra::Nx2SparseTileSize, Tegra::Nx2MaxSemaphoreRegions,
            Tegra::Nx2MaxSemaphoreRegions * (0x1000 / 4 / 64)};
        std::string why;
        if (!state.CheckLayout(limits, why)) {
            LOG_ERROR(Core, "Save state: SVST nx2:gpu blob for handle {:#x}: {}", blob.handle,
                      why);
            return false;
        }
        return true;
    }
    default:
        LOG_ERROR(Core, "Save state: SVST blob kind {} ({}, handle {:#x}) is unknown", blob.kind,
                  blob.handler_name, blob.handle);
        return false;
    }
}

std::optional<u32> ClaimedSyncpoint(const SavedBlob& blob) {
    if (blob.kind == ServiceBlobs::KindNx2Vi2) {
        ServiceBlobs::Nx2Vi2State state{};
        auto ar = Archive::ForRead(blob.data);
        if (state.Serialize(ar) && state.release_syncpoint != ~0U) {
            return state.release_syncpoint;
        }
    }
    return std::nullopt;
}

bool CheckFreshReservations(const Snapshot& snapshot, NvSyncpoints& nv,
                            const std::unordered_set<u32>& claimed,
                            const std::unordered_set<u32>& released) {
    const auto fresh = nv.CaptureTable();
    bool ok = true;
    for (u32 id = 0; id < NumSyncpoints; ++id) {
        if (fresh[id].reserved == 0 || released.contains(id)) {
            continue;
        }
        if (snapshot.nvdrv_table[id].reserved == 0) {
            LOG_ERROR(Core,
                      "Save state: SVST nvdrv syncpoint {} is allocated on this boot but was free "
                      "in the save",
                      id);
            ok = false;
        } else if (claimed.contains(id)) {
            LOG_ERROR(Core,
                      "Save state: SVST nvdrv syncpoint {} is allocated on this boot but belongs "
                      "to a restored service",
                      id);
            ok = false;
        }
    }
    return ok;
}

bool CheckSyncpointValues(Core::System& system, const Snapshot& snapshot) {
    auto& host1x = system.Host1x().GetSyncpointManager();
    bool ok = true;
    for (u32 id = 0; id < NumSyncpoints; ++id) {
        const u32 guest_delta = snapshot.guest_values[id] - host1x.GetGuestSyncpointValue(id);
        const u32 host_delta = snapshot.host_values[id] - host1x.GetHostSyncpointValue(id);
        if (guest_delta >= 0x80000000U || host_delta >= 0x80000000U) {
            LOG_ERROR(Core,
                      "Save state: SVST syncpoint {} is ahead of the save on this boot (guest {} vs "
                      "{}, host {} vs {})",
                      id, host1x.GetGuestSyncpointValue(id), snapshot.guest_values[id],
                      host1x.GetHostSyncpointValue(id), snapshot.host_values[id]);
            ok = false;
        }
    }
    return ok;
}

Result ValidateSnapshot(Core::System& system, const Snapshot& snapshot) {
    if (!ServiceInventory::HasValidated()) {
        LOG_ERROR(Core, "Save state: SVST needs a validated SVCI section");
        return Result::Unsupported;
    }
    const auto client_token = Kernel::KClientSession::GetStaticTypeObj().GetClassToken();
    Validated validated{};
    std::unordered_set<u32> claimed;
    std::set<std::pair<u32, u32>> bound;
    for (const auto& blob : snapshot.blobs) {
        if (!bound.emplace(blob.handle, blob.object_id).second) {
            LOG_ERROR(Core, "Save state: SVST has two states for handle {:#x} object {}",
                      blob.handle, blob.object_id);
            return Result::Corrupt;
        }
        if (!BlobKindMatchesHandler(blob.kind, blob.handler_name)) {
            LOG_ERROR(Core, "Save state: SVST blob kind {} does not belong to handler {}",
                      blob.kind, blob.handler_name);
            return Result::Corrupt;
        }
        if (!ServiceInventory::HasValidatedHandle(blob.handle, client_token, "KClientSession")) {
            LOG_ERROR(Core,
                      "Save state: SVST state of {} belongs to handle {:#x}, which SVCI does not "
                      "recreate",
                      blob.handler_name, blob.handle);
            return Result::LayoutMismatch;
        }
        if (!ServiceInventory::HasValidatedSessionObject(blob.handle, blob.object_id,
                                                         blob.handler_name)) {
            LOG_ERROR(Core,
                      "Save state: SVST state of {} belongs to handle {:#x} object {}, which SVCI "
                      "does not bind to that handler",
                      blob.handler_name, blob.handle, blob.object_id);
            return Result::LayoutMismatch;
        }
        if (!ValidateBlob(snapshot, blob, validated)) {
            return Result::Unsupported;
        }
        if (const auto id = ClaimedSyncpoint(blob)) {
            if (!claimed.insert(*id).second) {
                LOG_ERROR(Core, "Save state: SVST nvdrv syncpoint {} is claimed twice", *id);
                return Result::Corrupt;
            }
        }
    }
    auto* nv = FindNvdrvSyncpoints(system);
    if (nv == nullptr) {
        LOG_ERROR(Core, "Save state: SVST can't find the nvdrv service");
        return Result::Unsupported;
    }
    std::optional<s32> prev_fd;
    for (const auto& channel : snapshot.channel_syncpoints) {
        if (channel.fd < 0 || (prev_fd && channel.fd <= *prev_fd)) {
            LOG_ERROR(Core, "Save state: SVST GPU channel fd {} is invalid or out of order",
                      channel.fd);
            return Result::Corrupt;
        }
        prev_fd = channel.fd;
        if (!IsSavedChannelSyncpointValid(snapshot, channel)) {
            LOG_ERROR(Core,
                      "Save state: SVST GPU channel fd {} syncpoint {} is invalid or not reserved",
                      channel.fd, channel.syncpoint);
            return Result::Corrupt;
        }
        if (!claimed.insert(channel.syncpoint).second) {
            LOG_ERROR(Core, "Save state: SVST nvdrv syncpoint {} is claimed twice",
                      channel.syncpoint);
            return Result::Corrupt;
        }
    }
    if (!CheckFreshReservations(snapshot, *nv, claimed, {}) ||
        !CheckSyncpointValues(system, snapshot)) {
        return Result::LayoutMismatch;
    }
    std::scoped_lock lk{g_validated_mutex};
    g_validated = std::move(validated);
    return Result::Success;
}

Result ApplySnapshot(Core::System& system, const Snapshot& snapshot) {
    std::unordered_set<u32> claimed;
    for (const auto& blob : snapshot.blobs) {
        if (const auto id = ClaimedSyncpoint(blob)) {
            claimed.insert(*id);
        }
    }
    auto module = FindNvdrvModule(system);
    if (!module) {
        return Result::LayoutMismatch;
    }
    auto* nv = &module->GetContainer().GetSyncpointManager();
    std::unordered_set<u32> released;
    if (!CheckChannels(snapshot, *module, released)) {
        return Result::LayoutMismatch;
    }
    for (const auto& channel : snapshot.channel_syncpoints) {
        claimed.insert(channel.syncpoint);
    }
    if (!CheckFreshReservations(snapshot, *nv, claimed, released) ||
        !CheckSyncpointValues(system, snapshot)) {
        return Result::LayoutMismatch;
    }
    nv->RestoreTable(snapshot.nvdrv_table);
    std::size_t channel_index = 0;
    module->ForEachOpenFile([&](s32 fd, Service::Nvidia::Devices::nvdevice& device) {
        for (const auto& channel : snapshot.channel_syncpoints) {
            if (channel.fd == fd && device.SetChannelSyncpoint(channel.syncpoint)) {
                ++channel_index;
            }
        }
    });
    LOG_INFO(Core, "Save state: SVST re-pointed {} GPU channel syncpoints", channel_index);

    auto& host1x = system.Host1x().GetSyncpointManager();
    u64 increments = 0;
    for (u32 id = 0; id < NumSyncpoints; ++id) {
        increments += snapshot.guest_values[id] - host1x.GetGuestSyncpointValue(id);
        increments += snapshot.host_values[id] - host1x.GetHostSyncpointValue(id);
        host1x.AdvanceForSaveState(id, snapshot.guest_values[id], snapshot.host_values[id]);
    }

    std::vector<Service::SessionRequestHandlerPtr> pending_finish;
    pending_finish.reserve(snapshot.blobs.size());
    std::unordered_set<const Service::SessionRequestHandler*> bound_handlers;
    for (const auto& blob : snapshot.blobs) {
        bool is_domain = false;
        auto handler = FindHandler(system, blob.handle, blob.object_id, is_domain);
        if (handler && !bound_handlers.insert(handler.get()).second) {
            LOG_ERROR(Core, "Save state: SVST handle {:#x} object {} is saved twice",
                      blob.handle, blob.object_id);
            return Result::LayoutMismatch;
        }
        if (!handler) {
            LOG_ERROR(Core, "Save state: SVST handle {:#x} object {} has no handler after SVCI",
                      blob.handle, blob.object_id);
            return Result::LayoutMismatch;
        }
        if (blob.handler_name != handler->HandlerName()) {
            LOG_ERROR(Core, "Save state: SVST handle {:#x} object {} is {} now, {} in the save",
                      blob.handle, blob.object_id, handler->HandlerName(), blob.handler_name);
            return Result::LayoutMismatch;
        }
        const Service::SessionRequestHandler::SaveStateBlob runtime{blob.kind, blob.data};
        if (!handler->RestoreSaveState(runtime)) {
            LOG_ERROR(Core, "Save state: SVST {} (handle {:#x}) refused its saved state",
                      blob.handler_name, blob.handle);
            return Result::LayoutMismatch;
        }
        pending_finish.push_back(std::move(handler));
    }
    {
        std::scoped_lock lk{g_validated_mutex};
        g_pending_finish = std::move(pending_finish);
    }

    u32 reserved = 0;
    for (const auto& entry : snapshot.nvdrv_table) {
        reserved += entry.reserved;
    }
    LOG_INFO(Core,
             "Save state: SVST restored {} syncpoint increments, {} nvdrv syncpoints allocated, {} "
             "service states",
             increments, reserved, snapshot.blobs.size());
    return Result::Success;
}

template <typename Visit>
void ForEachSessionHandler(Core::System& system, Kernel::KProcess* process, Visit&& visit) {
    auto& kernel = system.Kernel();
    const auto& handle_table = process->GetHandleTable();
    const auto client_token = Kernel::KClientSession::GetStaticTypeObj().GetClassToken();
    std::unordered_set<const Service::SessionRequestHandler*> seen;
    auto capture = [&](Service::SessionRequestHandlerPtr handler, u32 handle, u32 object_id) {
        if (seen.insert(handler.get()).second) {
            visit(std::move(handler), handle, object_id);
        }
    };
    for (std::size_t i = 0; i < handle_table.GetTableSize(); ++i) {
        Kernel::Handle handle = 0;
        auto obj = handle_table.GetObjectByIndex(kernel, &handle, i);
        if (obj.IsNull() || obj->GetTypeObj().GetClassToken() != client_token) {
            continue;
        }
        auto* cs = obj->DynamicCast<Kernel::KClientSession*>();
        auto* parent = cs != nullptr ? cs->GetParent() : nullptr;
        if (parent == nullptr) {
            continue;
        }
        auto mgr = kernel.FindSessionRequestManager(&parent->GetServerSession());
        if (!mgr) {
            continue;
        }
        if (mgr->IsDomain()) {
            for (std::size_t d = 0; d < mgr->DomainHandlerCount(); ++d) {
                if (auto handler = mgr->DomainHandler(d).lock()) {
                    capture(std::move(handler), handle, static_cast<u32>(d + 1));
                }
            }
        } else if (mgr->HasSessionHandler()) {
            capture(mgr->SessionHandlerPtr(), handle, 0);
        }
    }
}

std::vector<SavedBlob> CaptureBlobs(Core::System& system, Kernel::KProcess* process,
                                    std::string& refusal) {
    std::vector<SavedBlob> blobs;
    ForEachSessionHandler(system, process, [&](Service::SessionRequestHandlerPtr handler,
                                               u32 handle, u32 object_id) {
        Service::SessionRequestHandler::SaveStateBlob runtime{};
        if (!handler->CaptureSaveState(runtime)) {
            if (!runtime.refusal.empty() && refusal.empty()) {
                refusal = fmt::format("{}: {}", handler->HandlerName(), runtime.refusal);
            }
            return;
        }
        blobs.push_back(SavedBlob{handle, object_id, handler->HandlerName(), runtime.kind,
                                  std::move(runtime.data)});
    });
    return blobs;
}

Result LoadSameBoot(Core::System& system, const Snapshot& snapshot, const LoadContext& ctx) {
    using Policy = Service::SessionRequestHandler::SameBootPolicy;
    auto* process = system.ApplicationProcess();
    if (process == nullptr) {
        return Result::NoApplication;
    }
    std::string refusal;
    const auto now = CaptureBlobs(system, process, refusal);
    if (!refusal.empty()) {
        LOG_ERROR(Core, "Save state: SVST same-boot load refused: can't capture live state of {}",
                  refusal);
        return Result::Unsupported;
    }
    const auto key = [](const SavedBlob& b) { return std::pair{b.handle, b.object_id}; };
    struct Change {
        const SavedBlob* saved;
        Service::SessionRequestHandlerPtr handler;
    };
    std::vector<Change> restores;
    u32 unchanged = 0;
    u32 kept = 0;
    std::set<std::pair<u32, u32>> bound;
    std::unordered_set<const Service::SessionRequestHandler*> bound_handlers;
    for (const auto& saved : snapshot.blobs) {
        if (!bound.emplace(saved.handle, saved.object_id).second ||
            !BlobKindMatchesHandler(saved.kind, saved.handler_name)) {
            LOG_ERROR(Core,
                      "Save state: SVST same-boot load refused: state of {} (handle {:#x} object "
                      "{}) is duplicated or has the wrong kind",
                      saved.handler_name, saved.handle, saved.object_id);
            return Result::Corrupt;
        }
        const auto live = std::ranges::find(now, key(saved), key);
        if (live != now.end() && live->handler_name == saved.handler_name &&
            live->kind == saved.kind && live->data == saved.data &&
            saved.kind != ServiceBlobs::KindNx2Syncpt) {
            ++unchanged;
            continue;
        }
        if (Validated checked{}; !ValidateBlob(snapshot, saved, checked)) {
            return Result::Corrupt;
        }
        bool is_domain = false;
        auto handler = FindHandler(system, saved.handle, saved.object_id, is_domain);
        if (!handler || handler->HandlerName() != saved.handler_name) {
            LOG_ERROR(Core, "Save state: SVST same-boot load refused: {} (handle {:#x}) is gone",
                      saved.handler_name, saved.handle);
            return Result::Unsupported;
        }
        if (!bound_handlers.insert(handler.get()).second) {
            LOG_ERROR(Core,
                      "Save state: SVST same-boot load refused: {} (handle {:#x}) is saved twice",
                      saved.handler_name, saved.handle);
            return Result::Corrupt;
        }
        if (saved.kind == ServiceBlobs::KindNx2Vi2) {
            ServiceBlobs::Nx2Vi2State saved_state{};
            auto saved_ar = Archive::ForRead(saved.data);
            if (!saved_state.Serialize(saved_ar) || saved_ar.Remaining() != 0) {
                LOG_ERROR(Core, "Save state: SVST nx2:vi2 blob for handle {:#x} is damaged: {}",
                          saved.handle, saved_ar.Error());
                return Result::Corrupt;
            }
            if (live != now.end() && live->kind == ServiceBlobs::KindNx2Vi2) {
                ServiceBlobs::Nx2Vi2State live_state{};
                auto live_ar = Archive::ForRead(live->data);
                if (live_state.Serialize(live_ar) &&
                    saved_state.release_syncpoint != live_state.release_syncpoint) {
                    LOG_ERROR(Core,
                              "Save state: SVST same-boot load refused: nx2:vi2 release syncpoint "
                              "{} saved, {} now",
                              saved_state.release_syncpoint, live_state.release_syncpoint);
                    return Result::Unsupported;
                }
            }
        }
        switch (handler->SaveStateSameBootPolicy()) {
        case Policy::Restore: {
            std::string why;
            const Service::SessionRequestHandler::SaveStateBlob blob{saved.kind, saved.data};
            if (!handler->CanRestoreSaveStateSameBoot(blob, why)) {
                LOG_ERROR(Core, "Save state: SVST same-boot load refused: {} (handle {:#x}): {}",
                          saved.handler_name, saved.handle, why);
                return Result::Unsupported;
            }
            restores.push_back({&saved, std::move(handler)});
            break;
        }
        case Policy::KeepCurrent:
            ++kept;
            if (ctx.phase == LoadPhase::Apply) {
                LOG_INFO(Core, "Save state: SVST same-boot load keeps the live state of {}",
                         saved.handler_name);
            }
            break;
        case Policy::Refuse:
            LOG_ERROR(Core,
                      "Save state: SVST same-boot load refused: the state of {} (handle {:#x}) "
                      "changed since the save and can't be put back",
                      saved.handler_name, saved.handle);
            return Result::Unsupported;
        }
    }
    for (const auto& live : now) {
        if (std::ranges::find(snapshot.blobs, key(live), key) == snapshot.blobs.end()) {
            LOG_ERROR(Core,
                      "Save state: SVST same-boot load refused: {} (handle {:#x}) has state the "
                      "save doesn't know",
                      live.handler_name, live.handle);
            return Result::Unsupported;
        }
    }
    auto& host1x = system.Host1x().GetSyncpointManager();
    auto module = FindNvdrvModule(system);
    auto* nv = module ? &module->GetContainer().GetSyncpointManager() : nullptr;
    if (!module) {
        if (!snapshot.channel_syncpoints.empty()) {
            LOG_ERROR(Core, "Save state: SVST same-boot load refused: nvdrv is missing");
            return Result::Unsupported;
        }
    } else {
        const auto live_channels = CaptureChannelSyncpoints(*module);
        if (live_channels.size() != snapshot.channel_syncpoints.size()) {
            LOG_ERROR(Core,
                      "Save state: SVST same-boot load refused: {} GPU channels open now, {} in "
                      "the save",
                      live_channels.size(), snapshot.channel_syncpoints.size());
            return Result::Unsupported;
        }
        for (std::size_t i = 0; i < live_channels.size(); ++i) {
            const auto& live_ch = live_channels[i];
            const auto& saved_ch = snapshot.channel_syncpoints[i];
            if (live_ch.fd != saved_ch.fd || live_ch.syncpoint != saved_ch.syncpoint ||
                !IsSavedChannelSyncpointValid(snapshot, saved_ch)) {
                LOG_ERROR(Core,
                          "Save state: SVST same-boot load refused: channel fd {} syncpoint {} "
                          "now vs fd {} syncpoint {} in the save",
                          live_ch.fd, live_ch.syncpoint, saved_ch.fd, saved_ch.syncpoint);
                return Result::Unsupported;
            }
        }
    }
    for (u32 id = 0; id < NumSyncpoints; ++id) {
        const u32 guest_back = host1x.GetGuestSyncpointValue(id) - snapshot.guest_values[id];
        const u32 host_back = host1x.GetHostSyncpointValue(id) - snapshot.host_values[id];
        if (guest_back >= 0x80000000U || host_back >= 0x80000000U ||
            snapshot.guest_values[id] > host1x.GetGuestSyncpointValue(id) ||
            snapshot.host_values[id] > host1x.GetHostSyncpointValue(id)) {
            LOG_ERROR(Core,
                      "Save state: SVST same-boot load refused: syncpoint {} is behind the save "
                      "(guest {} vs {}, host {} vs {})",
                      id, host1x.GetGuestSyncpointValue(id), snapshot.guest_values[id],
                      host1x.GetHostSyncpointValue(id), snapshot.host_values[id]);
            return Result::Unsupported;
        }
        if (host_back != 0 && host1x.HasPendingHostActions(id)) {
            LOG_ERROR(Core,
                      "Save state: SVST same-boot load refused: syncpoint {} has pending host "
                      "actions across a rewind from {} to {}",
                      id, host1x.GetHostSyncpointValue(id), snapshot.host_values[id]);
            return Result::Unsupported;
        }
    }
    if (ctx.phase == LoadPhase::Validate) {
        Validated validated{};
        for (const auto& saved : snapshot.blobs) {
            if (saved.kind == ServiceBlobs::KindNx2Vi2 &&
                !ValidateBlob(snapshot, saved, validated)) {
                return Result::Corrupt;
            }
        }
        std::scoped_lock lk{g_validated_mutex};
        g_validated = std::move(validated);
        return Result::Success;
    }
    u32 rewound = 0;
    for (u32 id = 0; id < NumSyncpoints; ++id) {
        if (host1x.GetGuestSyncpointValue(id) != snapshot.guest_values[id] ||
            host1x.GetHostSyncpointValue(id) != snapshot.host_values[id]) {
            host1x.RewindForSaveState(id, snapshot.guest_values[id], snapshot.host_values[id]);
            ++rewound;
        }
    }
    if (nv != nullptr) {
        nv->RestoreTable(snapshot.nvdrv_table);
    }
    LOG_INFO(Core, "Save state: SVST same-boot load moved {} syncpoints back to the saved values",
             rewound);
    std::stable_partition(restores.begin(), restores.end(), [](const Change& change) {
        return change.saved->kind != ServiceBlobs::KindNx2Syncpt;
    });
    std::vector<Service::SessionRequestHandlerPtr> pending_finish;
    pending_finish.reserve(restores.size());
    for (const auto& change : restores) {
        const Service::SessionRequestHandler::SaveStateBlob blob{change.saved->kind,
                                                                 change.saved->data};
        if (!change.handler->RestoreSaveStateSameBoot(blob)) {
            LOG_CRITICAL(Core, "Save state: SVST same-boot restore of {} failed",
                         change.saved->handler_name);
            return Result::LayoutMismatch;
        }
        pending_finish.push_back(change.handler);
    }
    {
        std::scoped_lock lk{g_validated_mutex};
        g_pending_finish = std::move(pending_finish);
    }
    LOG_INFO(Core,
             "Save state: SVST same-boot load: {} service states unchanged, {} restored, {} kept",
             unchanged, restores.size(), kept);
    return Result::Success;
}

}

ServiceHold::~ServiceHold() {
    Release();
}

bool ServiceHold::Acquire(Core::System& system, std::string& refusal) {
    auto* process = system.ApplicationProcess();
    if (process == nullptr) {
        return true;
    }
    bool ok = true;
    ForEachSessionHandler(system, process, [&](Service::SessionRequestHandlerPtr handler, u32,
                                               u32) {
        if (!ok) {
            return;
        }
        std::string why;
        if (m_held.size() == m_held.capacity()) {
            const std::size_t current = m_held.capacity();
            const std::size_t next = current < 16 ? 16 : current + current / 2;
            m_held.reserve(next > current ? next : current + 1);
        }
        if (!handler->HoldForSaveState(why)) {
            refusal = fmt::format("{}: {}", handler->HandlerName(), why);
            ok = false;
            return;
        }
        m_held.push_back(std::move(handler));
    });
    if (!ok) {
        Release();
    }
    return ok;
}

void ServiceHold::Release() {
    for (auto it = m_held.rbegin(); it != m_held.rend(); ++it) {
        (*it)->ReleaseSaveStateHold();
    }
    m_held.clear();
}

Result Save(Core::System& system, Archive& ar) {
    auto* process = system.ApplicationProcess();
    if (process == nullptr) {
        return Result::NoApplication;
    }
    Snapshot snapshot{};
    auto& host1x = system.Host1x().GetSyncpointManager();
    u32 host_behind = 0;
    for (u32 id = 0; id < NumSyncpoints; ++id) {
        snapshot.guest_values[id] = host1x.GetGuestSyncpointValue(id);
        snapshot.host_values[id] = host1x.GetHostSyncpointValue(id);
        if (snapshot.guest_values[id] != snapshot.host_values[id]) {
            ++host_behind;
            LOG_INFO(Core, "Save state: SVST syncpoint {} guest {} host {}", id,
                     snapshot.guest_values[id], snapshot.host_values[id]);
        }
    }
    auto* nv = FindNvdrvSyncpoints(system);
    if (nv == nullptr) {
        LOG_ERROR(Core, "Save state: SVST can't find the nvdrv service");
        return Result::Unsupported;
    }
    snapshot.nvdrv_table = nv->CaptureTable();
    if (auto module = FindNvdrvModule(system)) {
        snapshot.channel_syncpoints = CaptureChannelSyncpoints(*module);
    }
    for (const auto& channel : snapshot.channel_syncpoints) {
        LOG_INFO(Core, "Save state: SVST GPU channel fd {} syncpoint {}", channel.fd,
                 channel.syncpoint);
    }

    std::string refusal;
    snapshot.blobs = CaptureBlobs(system, process, refusal);

    if (!refusal.empty()) {
        LOG_ERROR(Core, "Save state: SVST can't save {}", refusal);
        return Result::Unsupported;
    }
    const Result result = Serialize(ar, snapshot);
    if (result == Result::Success) {
        u32 reserved = 0;
        for (const auto& entry : snapshot.nvdrv_table) {
            reserved += entry.reserved;
        }
        LOG_INFO(Core,
                 "Save state: SVST {} service states, {} nvdrv syncpoints allocated, {} syncpoints "
                 "with host behind guest",
                 snapshot.blobs.size(), reserved, host_behind);
        for (const auto& blob : snapshot.blobs) {
            LOG_INFO(Core, "Save state: SVST state of {} (handle {:#x} object {}, kind {}, {} bytes)",
                     blob.handler_name, blob.handle, blob.object_id, blob.kind, blob.data.size());
        }
    }
    return result;
}

Result Load(Core::System& system, Archive& ar, u32 version, const LoadContext& ctx) {
    (void)version;
    Snapshot snapshot{};
    if (const Result result = Serialize(ar, snapshot); result != Result::Success) {
        return result;
    }
    if (!ctx.fresh_boot) {
        return LoadSameBoot(system, snapshot, ctx);
    }
    if (ctx.phase == LoadPhase::Validate) {
        return ValidateSnapshot(system, snapshot);
    }
    return ApplySnapshot(system, snapshot);
}

u32 MayCreateTimingEventCount(std::string_view name) {
    std::scoped_lock lk{g_validated_mutex};
    if (!g_validated.has_value()) {
        return 0;
    }
    const auto it = g_validated->timing_events.find(std::string{name});
    return it != g_validated->timing_events.end() ? it->second : 0;
}

std::optional<u64> ExpectedTimingEvents(std::string_view name) {
    std::scoped_lock lk{g_validated_mutex};
    if (!g_validated.has_value() || name != ServiceBlobs::Nx2Vi2State::ReleaseEventName) {
        return std::nullopt;
    }
    return g_validated->vi2_releases;
}

bool HasPendingFinish() {
    std::scoped_lock lk{g_validated_mutex};
    return !g_pending_finish.empty();
}

void FinishNextRestore() {
    Service::SessionRequestHandlerPtr handler;
    {
        std::scoped_lock lk{g_validated_mutex};
        if (g_pending_finish.empty()) {
            return;
        }
        handler = std::move(g_pending_finish.front());
        g_pending_finish.erase(g_pending_finish.begin());
    }
    handler->FinishSaveStateRestore();
}

void ClearValidated() {
    std::scoped_lock lk{g_validated_mutex};
    g_validated.reset();
    g_pending_finish.clear();
}

}
