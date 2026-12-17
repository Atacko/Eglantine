// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <array>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include "common/logging.h"
#include "core/core.h"
#include "core/hle/kernel/k_client_session.h"
#include "core/hle/kernel/k_handle_table.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/kernel/k_server_session.h"
#include "core/hle/kernel/k_session.h"
#include "core/hle/kernel/kernel.h"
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

namespace Core::SaveState::ServiceState {

namespace {

using Common::SaveState::Archive;
using NvSyncpoints = Service::Nvidia::NvCore::SyncpointManager;

constexpr std::size_t NumSyncpoints = NvSyncpoints::NumSyncpoints;
static_assert(NumSyncpoints == Tegra::Host1x::SyncpointManager::NUM_MAX_SYNCPOINTS);

struct SavedBlob {
    u32 handle = 0;
    u32 object_id = 0; ///< 0 for the session handler, else the domain object id
    std::string handler_name;
    u32 kind = 0;
    std::vector<u8> data;
};

/// An nvdrv GPU channel file descriptor and the syncpoint it allocated when opened.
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
    std::unordered_set<std::string> timing_events;
};
std::mutex g_validated_mutex;
std::optional<Validated> g_validated;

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
        // handle + object id + kind + two length words at least.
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

/// GPU channel fds open now and their current syncpoints.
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

/// Channel fds SVCI's replayed Open commands created must be the saved ones: their fresh
/// syncpoints are given up for the saved ids. Fills `fresh_ids` with the ids they hold now.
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
            snapshot.channel_syncpoints[i].syncpoint >= NumSyncpoints ||
            snapshot.nvdrv_table[snapshot.channel_syncpoints[i].syncpoint].reserved == 0) {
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

/// The HLE handler behind a client session handle (object_id 0) or one of its domain objects.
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

/// Decodes a blob and adds the timing events its Apply will create. Logs and returns false if it
/// isn't understood.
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
            out.timing_events.emplace(ServiceBlobs::Nx2Vi2State::ReleaseEventName);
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
        for (const auto& request : state.pending) {
            if (request.syncpoint >= NumSyncpoints) {
                LOG_ERROR(Core, "Save state: SVST nx2:syncpt slot {:#x} waits on syncpoint {}",
                          request.slot, request.syncpoint);
                return false;
            }
        }
        return true;
    }
    case ServiceBlobs::KindNx2Gsv: {
        ServiceBlobs::Nx2GsvState state{};
        auto ar = Archive::ForRead(blob.data);
        if (!state.Serialize(ar)) {
            LOG_ERROR(Core, "Save state: SVST nx2:gsv blob for handle {:#x} is damaged: {}",
                      blob.handle, ar.Error());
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
        return true;
    }
    default:
        LOG_ERROR(Core, "Save state: SVST blob kind {} ({}, handle {:#x}) is unknown", blob.kind,
                  blob.handler_name, blob.handle);
        return false;
    }
}

/// nvdrv syncpoint ids a blob's handler takes from the restored allocation table.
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

/// The fresh boot's reservations must be a subset of the saved ones (same ids for the same
/// owners), or a service that replay recreated holds an id the save gave someone else.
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

/// Raising a value takes (saved - current) increments; refuse values that would have to go back.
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
    for (const auto& blob : snapshot.blobs) {
        if (!ServiceInventory::HasValidatedHandle(blob.handle, client_token, "KClientSession")) {
            LOG_ERROR(Core,
                      "Save state: SVST state of {} belongs to handle {:#x}, which SVCI does not "
                      "recreate",
                      blob.handler_name, blob.handle);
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
    for (const auto& channel : snapshot.channel_syncpoints) {
        if (!claimed.insert(channel.syncpoint).second) {
            LOG_ERROR(Core, "Save state: SVST nvdrv syncpoint {} is claimed twice",
                      channel.syncpoint);
            return Result::Corrupt;
        }
    }
    // Before SVCI's replay no GPU channel is open yet, so nothing is released here.
    if (!CheckFreshReservations(snapshot, *nv, claimed, {}) ||
        !CheckSyncpointValues(system, snapshot)) {
        return Result::LayoutMismatch;
    }
    std::scoped_lock lk{g_validated_mutex};
    g_validated = std::move(validated);
    return Result::Success;
}

Result ApplySnapshot(Core::System& system, const Snapshot& snapshot) {
    // Rechecked: SVCI's replayed commands ran in between.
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
    // Channels give up their fresh ids (one may be another owner's saved id) for the saved ones.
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

    // No guest actions or waiters exist yet (the game hasn't run); each guest increment also
    // mirrors into gsv's syncpt page, which ends at the value PMEM already wrote.
    auto& host1x = system.Host1x().GetSyncpointManager();
    u64 increments = 0;
    for (u32 id = 0; id < NumSyncpoints; ++id) {
        while (host1x.GetGuestSyncpointValue(id) != snapshot.guest_values[id]) {
            host1x.IncrementGuest(id);
            ++increments;
        }
        while (host1x.GetHostSyncpointValue(id) != snapshot.host_values[id]) {
            host1x.IncrementHost(id);
            ++increments;
        }
    }

    for (const auto& blob : snapshot.blobs) {
        bool is_domain = false;
        auto handler = FindHandler(system, blob.handle, blob.object_id, is_domain);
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

/// The runtime state of every service the process holds a session to (handlers that have any),
/// in handle-table order. `refusal` names the first handler whose state can't be saved.
std::vector<SavedBlob> CaptureBlobs(Core::System& system, Kernel::KProcess* process,
                                    std::string& refusal) {
    std::vector<SavedBlob> blobs;
    auto& kernel = system.Kernel();
    const auto& handle_table = process->GetHandleTable();
    const auto client_token = Kernel::KClientSession::GetStaticTypeObj().GetClassToken();
    std::unordered_set<const Service::SessionRequestHandler*> seen;
    auto capture = [&](Service::SessionRequestHandler& handler, u32 handle, u32 object_id) {
        if (!seen.insert(&handler).second) {
            return;
        }
        Service::SessionRequestHandler::SaveStateBlob runtime{};
        if (!handler.CaptureSaveState(runtime)) {
            if (!runtime.refusal.empty() && refusal.empty()) {
                refusal = fmt::format("{}: {}", handler.HandlerName(), runtime.refusal);
            }
            return;
        }
        blobs.push_back(SavedBlob{handle, object_id, handler.HandlerName(), runtime.kind,
                                           std::move(runtime.data)});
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
                    capture(*handler, handle, static_cast<u32>(d + 1));
                }
            }
        } else if (mgr->HasSessionHandler()) {
            capture(mgr->SessionHandler(), handle, 0);
        }
    }
    return blobs;
}

/// Same-boot load: sessions are not recreated (SVCI leaves them), so each service's live state is
/// compared with the saved one. Equal: nothing to do. Different: the handler's same-boot policy
/// decides (restore, keep on purpose, or refuse the load). Syncpoint values only go forward and
/// are left as they are; the restored guest's waits on lower values pass at once.
Result LoadSameBoot(Core::System& system, const Snapshot& snapshot, const LoadContext& ctx) {
    using Policy = Service::SessionRequestHandler::SameBootPolicy;
    auto* process = system.ApplicationProcess();
    if (process == nullptr) {
        return Result::NoApplication;
    }
    std::string refusal;
    const auto now = CaptureBlobs(system, process, refusal);
    const auto key = [](const SavedBlob& b) { return std::pair{b.handle, b.object_id}; };
    struct Change {
        const SavedBlob* saved;
        Service::SessionRequestHandlerPtr handler;
    };
    std::vector<Change> restores;
    u32 unchanged = 0;
    u32 kept = 0;
    for (const auto& saved : snapshot.blobs) {
        const auto live = std::ranges::find(now, key(saved), key);
        // Always re-register pending syncpt slots after counter rewind, even when their saved
        // targets match the live ones (RewindForSaveState adjusts existing actions relatively).
        if (live != now.end() && live->handler_name == saved.handler_name &&
            live->kind == saved.kind && live->data == saved.data &&
            saved.kind != ServiceBlobs::KindNx2Syncpt) {
            ++unchanged;
            continue;
        }
        bool is_domain = false;
        auto handler = FindHandler(system, saved.handle, saved.object_id, is_domain);
        if (!handler || handler->HandlerName() != saved.handler_name) {
            LOG_ERROR(Core, "Save state: SVST same-boot load refused: {} (handle {:#x}) is gone",
                      saved.handler_name, saved.handle);
            return Result::Unsupported;
        }
        switch (handler->SaveStateSameBootPolicy()) {
        case Policy::Restore:
            restores.push_back({&saved, std::move(handler)});
            break;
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
    // The guest counts fences from the saved syncpoint values (in restored memory and in the
    // nvdrv table): values left ahead would make every later wait pass at once, e.g. presents
    // shown before the GPU drew them. Only rewinding is possible on the same boot.
    auto& host1x = system.Host1x().GetSyncpointManager();
    auto* nv = FindNvdrvSyncpoints(system);
    for (u32 id = 0; id < NumSyncpoints; ++id) {
        const u32 guest_back = host1x.GetGuestSyncpointValue(id) - snapshot.guest_values[id];
        const u32 host_back = host1x.GetHostSyncpointValue(id) - snapshot.host_values[id];
        if (guest_back >= 0x80000000U || host_back >= 0x80000000U) {
            LOG_ERROR(Core,
                      "Save state: SVST same-boot load refused: syncpoint {} is behind the save "
                      "(guest {} vs {}, host {} vs {})",
                      id, host1x.GetGuestSyncpointValue(id), snapshot.guest_values[id],
                      host1x.GetHostSyncpointValue(id), snapshot.host_values[id]);
            return Result::Unsupported;
        }
    }
    if (ctx.phase == LoadPhase::Validate) {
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
    // nx2:syncpt last: its restored slot requests register syncpoint actions, which fire at once
    // for a value already reached, so the syncpoints other restores put back (the video
    // decoder's) must be back first.
    std::stable_partition(restores.begin(), restores.end(), [](const Change& change) {
        return change.saved->kind != ServiceBlobs::KindNx2Syncpt;
    });
    for (const auto& change : restores) {
        const Service::SessionRequestHandler::SaveStateBlob blob{change.saved->kind,
                                                                 change.saved->data};
        if (!change.handler->RestoreSaveStateSameBoot(blob)) {
            LOG_CRITICAL(Core, "Save state: SVST same-boot restore of {} failed",
                         change.saved->handler_name);
            return Result::LayoutMismatch;
        }
    }
    LOG_INFO(Core,
             "Save state: SVST same-boot load: {} service states unchanged, {} restored, {} kept",
             unchanged, restores.size(), kept);
    return Result::Success;
}

} // namespace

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

bool MayCreateTimingEvent(std::string_view name) {
    std::scoped_lock lk{g_validated_mutex};
    return g_validated.has_value() && g_validated->timing_events.contains(std::string{name});
}

void ClearValidated() {
    std::scoped_lock lk{g_validated_mutex};
    g_validated.reset();
}

} // namespace Core::SaveState::ServiceState
