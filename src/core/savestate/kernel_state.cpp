// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <fmt/ranges.h>

#include "common/cpu_features.h"
#include "core/core_timing.h"
#include "common/alignment.h"
#include "common/logging.h"
#include "common/scope_exit.h"
#include "core/core.h"
#include "core/hardware_properties.h"
#include "core/hle/kernel/k_auto_object.h"
#include "core/hle/kernel/k_handle_table.h"
#include "core/hle/kernel/k_hardware_timer.h"
#include "core/hle/kernel/k_light_lock.h"
#include "core/hle/kernel/k_memory_block.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/kernel/k_resource_limit.h"
#include "core/hle/kernel/k_scheduler.h"
#include "core/hle/kernel/k_scoped_resource_reservation.h"
#include "core/hle/kernel/k_thread.h"
#include "core/hle/kernel/kernel.h"
#include "core/hle/kernel/physical_core.h"
#include "core/hle/kernel/svc.h"
#include "core/hle/kernel/svc_common.h"
#include "core/hle/kernel/svc_results.h"
#include "core/hle/kernel/svc_types.h"
#include "core/hle/result.h"
#include "core/savestate/cpu_state.h"
#include "core/savestate/kernel_state.h"
#include "core/savestate/page_table_state.h"
#include "core/savestate/service_inventory.h"

namespace Core::SaveState::KernelState {

namespace {

using Common::SaveState::Archive;

enum class WaitKind : u8 {
    None = 0,
    WaitSynchronization = 1,
    ArbitrateLock = 2,
    WaitForAddress = 3,
    SleepThread = 4,
    SendSyncRequest = 5,
    WaitProcessWideKeyAtomic = 6,
    ReplyAndReceive = 7,
    SendSyncRequestWithUserBuffer = 8,
    SendSyncRequestLight = 9,
    ReplyAndReceiveLight = 10,
    Unknown = 11,
};

struct SavedHandleEntry {
    u32 handle = 0;
    u16 class_token = 0;
    std::string type_name;
    u64 thread_id = 0;
    u64 object_ptr = 0;
};

struct SavedThreadRecord {
    u64 thread_id = 0;
    std::vector<u32> handles;
    u16 state = 0;
    u16 raw_state = 0;
    s32 priority = 0;
    s32 base_priority = 0;
    s32 virtual_ideal_core_id = 0;
    u64 virtual_affinity_mask = 0;
    s32 physical_ideal_core_id = 0;
    u64 physical_affinity_mask = 0;
    s32 active_core = 0;
    s32 current_core = 0;
    u32 suspend_flags = 0;
    u32 suspend_request_mask = 0;
    u64 tls_address = 0;
    u32 debug_wait_reason = 0;
    u8 wait_kind = 0;
    u8 wait_is_idempotent = 0;
    s64 abs_deadline_tick = 0;
    u8 svc_valid = 0;
    u32 svc_number = 0;
    std::array<u64, 8> svc_args{};
    u32 thread_type = 0;
    u64 stack_top = 0;
    u64 argument = 0;
    std::array<u8, Kernel::Svc::ThreadLocalRegionSize> tls_bytes{};
    u32 wait_result = 0;
    s32 synced_index = -1;
    u8 wait_in_condvar_tree = 0;
};

struct KernelSnapshot {
    u64 program_id = 0;
    u8 is_64bit = 0;
    s64 saved_global_tick = 0;
    u64 plr_address = 0;
    std::array<u8, Kernel::Svc::ThreadLocalRegionSize> plr_bytes{};
    std::vector<SavedHandleEntry> handles;
    std::vector<SavedThreadRecord> threads;
};

constexpr size_t MinSerializedHandleBytesV1 =
    sizeof(u32) + sizeof(u16) + sizeof(u64) + sizeof(u64);
constexpr size_t MinSerializedHandleBytesV2 = MinSerializedHandleBytesV1 + sizeof(u64);

constexpr size_t MinSerializedThreadBytesV1 =
    sizeof(u64) + sizeof(u64) + sizeof(u16) + sizeof(u16) + sizeof(s32) + sizeof(s32) +
    sizeof(s32) + sizeof(u64) + sizeof(s32) + sizeof(u64) + sizeof(s32) + sizeof(s32) +
    sizeof(u32) + sizeof(u32) + sizeof(u64) + sizeof(u32) + sizeof(u8) + sizeof(u8) +
    sizeof(s64) + sizeof(u8) + sizeof(u32) + sizeof(std::array<u64, 8>);
constexpr size_t MinSerializedThreadBytesV2 =
    MinSerializedThreadBytesV1 + sizeof(u32) + sizeof(u64) + sizeof(u64);
constexpr size_t MinSerializedThreadBytesV4 =
    MinSerializedThreadBytesV2 + sizeof(u32) + sizeof(s32) + sizeof(u8);

constexpr std::array GuestSuspendTypes{
    Kernel::SuspendType::Process,
    Kernel::SuspendType::Thread,
    Kernel::SuspendType::Debug,
    Kernel::SuspendType::Backtrace,
    Kernel::SuspendType::Init,
};

constexpr u32 SuspendBit(Kernel::SuspendType type) {
    return 1U << (static_cast<u32>(Kernel::ThreadState::SuspendShift) + static_cast<u32>(type));
}

std::string_view WaitKindName(u8 raw_kind) {
    switch (static_cast<WaitKind>(raw_kind)) {
    case WaitKind::None:
        return "None";
    case WaitKind::WaitSynchronization:
        return "WaitSynchronization";
    case WaitKind::ArbitrateLock:
        return "ArbitrateLock";
    case WaitKind::WaitForAddress:
        return "WaitForAddress";
    case WaitKind::SleepThread:
        return "SleepThread";
    case WaitKind::SendSyncRequest:
        return "SendSyncRequest";
    case WaitKind::WaitProcessWideKeyAtomic:
        return "WaitProcessWideKeyAtomic";
    case WaitKind::ReplyAndReceive:
        return "ReplyAndReceive";
    case WaitKind::SendSyncRequestWithUserBuffer:
        return "SendSyncRequestWithUserBuffer";
    case WaitKind::SendSyncRequestLight:
        return "SendSyncRequestLight";
    case WaitKind::ReplyAndReceiveLight:
        return "ReplyAndReceiveLight";
    case WaitKind::Unknown:
        return "Unknown";
    }
    return "Unknown";
}

std::string_view ThreadStateName(Kernel::ThreadState state) {
    switch (state & Kernel::ThreadState::Mask) {
    case Kernel::ThreadState::Initialized:
        return "Initialized";
    case Kernel::ThreadState::Waiting:
        return "Waiting";
    case Kernel::ThreadState::Runnable:
        return "Runnable";
    case Kernel::ThreadState::Terminated:
        return "Terminated";
    default:
        return "Unknown";
    }
}

bool IsValidThreadState(Kernel::ThreadState state) {
    switch (state) {
    case Kernel::ThreadState::Initialized:
    case Kernel::ThreadState::Waiting:
    case Kernel::ThreadState::Runnable:
    case Kernel::ThreadState::Terminated:
        return true;
    default:
        return false;
    }
}

bool IsRunningLifecycleState(Kernel::ThreadState state) {
    return state != Kernel::ThreadState::Initialized && state != Kernel::ThreadState::Terminated;
}

bool NeedsThreadReplacement(Kernel::ThreadState cur_state, Kernel::ThreadState saved_state,
                            bool fresh_boot) {
    return (cur_state == Kernel::ThreadState::Terminated &&
            saved_state != Kernel::ThreadState::Terminated) ||
           (saved_state == Kernel::ThreadState::Initialized &&
            cur_state != Kernel::ThreadState::Initialized) ||
           (fresh_boot && cur_state == Kernel::ThreadState::Initialized &&
            saved_state == Kernel::ThreadState::Terminated);
}

bool IsValidHandleEncoding(const Kernel::KHandleTable& handle_table, Kernel::Handle handle) {
    if (handle == Kernel::Svc::InvalidHandle || Kernel::Svc::IsPseudoHandle(handle)) {
        return false;
    }
    const u32 index = handle & 0x7FFFU;
    const u32 linear_id = (handle >> 15) & 0x7FFFU;
    const u32 reserved = handle >> 30;
    return reserved == 0 && linear_id != 0 && index < handle_table.GetTableSize();
}

std::pair<WaitKind, bool> ClassifyWait(Kernel::ThreadState state,
                                       const Kernel::KThread::SvcEntrySnapshot& svc,
                                       bool in_condvar_tree) {
    if (state != Kernel::ThreadState::Waiting) {
        return {WaitKind::None, false};
    }
    if (!svc.valid) {
        return {WaitKind::Unknown, false};
    }

    switch (static_cast<Kernel::Svc::SvcId>(svc.svc_number)) {
    case Kernel::Svc::SvcId::WaitSynchronization:
        return {WaitKind::WaitSynchronization, true};
    case Kernel::Svc::SvcId::ArbitrateLock:
        return {WaitKind::ArbitrateLock, true};
    case Kernel::Svc::SvcId::WaitForAddress: {
        switch (static_cast<Kernel::Svc::ArbitrationType>(static_cast<u32>(svc.args[1]))) {
        case Kernel::Svc::ArbitrationType::WaitIfLessThan:
        case Kernel::Svc::ArbitrationType::WaitIfEqual:
        case Kernel::Svc::ArbitrationType::WaitIfEqual64:
            return {WaitKind::WaitForAddress, true};
        default:
            return {WaitKind::WaitForAddress, false};
        }
    }
    case Kernel::Svc::SvcId::SleepThread:
        return {WaitKind::SleepThread, true};
    case Kernel::Svc::SvcId::SendSyncRequest:
        return {WaitKind::SendSyncRequest, true};
    case Kernel::Svc::SvcId::WaitProcessWideKeyAtomic:
        return {WaitKind::WaitProcessWideKeyAtomic, in_condvar_tree};
    case Kernel::Svc::SvcId::ReplyAndReceive:
    case Kernel::Svc::SvcId::ReplyAndReceiveWithUserBuffer:
        return {WaitKind::ReplyAndReceive, false};
    case Kernel::Svc::SvcId::SendSyncRequestWithUserBuffer:
        return {WaitKind::SendSyncRequestWithUserBuffer, false};
    case Kernel::Svc::SvcId::SendSyncRequestLight:
        return {WaitKind::SendSyncRequestLight, false};
    case Kernel::Svc::SvcId::ReplyAndReceiveLight:
        return {WaitKind::ReplyAndReceiveLight, false};
    default:
        return {WaitKind::Unknown, false};
    }
}

void CaptureHandleTable(Kernel::KernelCore& kernel, const Kernel::KProcess& process,
                        std::vector<SavedHandleEntry>& out_handles,
                        std::unordered_map<u64, std::vector<u32>>* out_thread_handles) {
    out_handles.clear();
    if (out_thread_handles != nullptr) {
        out_thread_handles->clear();
    }

    const auto& handle_table = process.GetHandleTable();
    const size_t table_size = handle_table.GetTableSize();
    out_handles.reserve(handle_table.GetCount());

    for (size_t i = 0; i < table_size; ++i) {
        Kernel::Handle handle = Kernel::Svc::InvalidHandle;
        Kernel::KScopedAutoObject<Kernel::KAutoObject> obj =
            handle_table.GetObjectByIndex(kernel, &handle, i);
        if (obj.IsNull()) {
            continue;
        }

        const u16 class_token = obj->GetTypeObj().GetClassToken();
        const char* raw_name = obj->GetTypeName();
        u64 thread_id = 0;
        if (const auto* thread = obj->DynamicCast<const Kernel::KThread*>(); thread != nullptr) {
            thread_id = thread->GetThreadId();
            if (out_thread_handles != nullptr) {
                (*out_thread_handles)[thread_id].push_back(handle);
            }
        }

        out_handles.push_back(SavedHandleEntry{
            .handle = handle,
            .class_token = class_token,
            .type_name = raw_name != nullptr ? std::string{raw_name} : std::string{},
            .thread_id = thread_id,
            .object_ptr = reinterpret_cast<u64>(obj.GetPointerUnsafe()),
        });
    }

    std::sort(out_handles.begin(), out_handles.end(),
              [](const SavedHandleEntry& lhs, const SavedHandleEntry& rhs) {
                  return lhs.handle < rhs.handle;
              });
    if (out_thread_handles != nullptr) {
        for (auto& [tid, handles] : *out_thread_handles) {
            (void)tid;
            std::sort(handles.begin(), handles.end());
        }
    }
}

Result SerializeSnapshot(Archive& ar, KernelSnapshot& snapshot, u32 version) {
    ar.Do(snapshot.program_id);
    ar.Do(snapshot.is_64bit);
    ar.Do(snapshot.saved_global_tick);

    if (version >= 2) {
        ar.Do(snapshot.plr_address);
        if (snapshot.plr_address != 0) {
            ar.Do(snapshot.plr_bytes);
        }
    }

    const size_t min_handle_bytes =
        version >= 2 ? MinSerializedHandleBytesV2 : MinSerializedHandleBytesV1;
    u64 handle_count = snapshot.handles.size();
    ar.Do(handle_count);
    if (!ar.Ok()) {
        return Result::Corrupt;
    }
    if (ar.IsReading()) {
        if (handle_count > ar.Remaining() / min_handle_bytes) {
            ar.Fail("kernel handle count exceeds the remaining data");
            return Result::Corrupt;
        }
        snapshot.handles.resize(static_cast<size_t>(handle_count));
    }
    for (auto& entry : snapshot.handles) {
        ar.Do(entry.handle);
        ar.Do(entry.class_token);
        ar.Do(entry.type_name);
        ar.Do(entry.thread_id);
        if (version >= 2) {
            ar.Do(entry.object_ptr);
        }
    }

    const size_t min_thread_bytes = version >= 4   ? MinSerializedThreadBytesV4
                                    : version >= 2 ? MinSerializedThreadBytesV2
                                                   : MinSerializedThreadBytesV1;
    u64 thread_count = snapshot.threads.size();
    ar.Do(thread_count);
    if (!ar.Ok()) {
        return Result::Corrupt;
    }
    if (ar.IsReading()) {
        if (thread_count > ar.Remaining() / min_thread_bytes) {
            ar.Fail("kernel thread count exceeds the remaining data");
            return Result::Corrupt;
        }
        snapshot.threads.resize(static_cast<size_t>(thread_count));
    }
    for (auto& rec : snapshot.threads) {
        ar.Do(rec.thread_id);
        ar.Do(rec.handles);
        ar.Do(rec.state);
        ar.Do(rec.raw_state);
        ar.Do(rec.priority);
        ar.Do(rec.base_priority);
        ar.Do(rec.virtual_ideal_core_id);
        ar.Do(rec.virtual_affinity_mask);
        ar.Do(rec.physical_ideal_core_id);
        ar.Do(rec.physical_affinity_mask);
        ar.Do(rec.active_core);
        ar.Do(rec.current_core);
        ar.Do(rec.suspend_flags);
        ar.Do(rec.suspend_request_mask);
        ar.Do(rec.tls_address);
        ar.Do(rec.debug_wait_reason);
        ar.Do(rec.wait_kind);
        ar.Do(rec.wait_is_idempotent);
        ar.Do(rec.abs_deadline_tick);
        ar.Do(rec.svc_valid);
        ar.Do(rec.svc_number);
        ar.Do(rec.svc_args);
        if (version >= 2) {
            ar.Do(rec.thread_type);
            ar.Do(rec.stack_top);
            ar.Do(rec.argument);
            if (version >= 2 && rec.tls_address == 0) {
            LOG_ERROR(Core, "Save state: user thread {:#x} has zero TLS address", rec.thread_id);
            return Result::Corrupt;
        }
        if (rec.tls_address != 0) {
                ar.Do(rec.tls_bytes);
            }
        }
        if (version >= 3) {
            ar.Do(rec.wait_result);
            ar.Do(rec.synced_index);
        }
        if (version >= 4) {
            ar.Do(rec.wait_in_condvar_tree);
        }
    }

    return ar.Ok() ? Result::Success : Result::Corrupt;
}

bool IsPendingSvcReturnSupported(u32 svc_number) {
    switch (static_cast<Kernel::Svc::SvcId>(svc_number)) {
    case Kernel::Svc::SvcId::SleepThread:
    case Kernel::Svc::SvcId::WaitSynchronization:
    case Kernel::Svc::SvcId::ArbitrateLock:
    case Kernel::Svc::SvcId::WaitProcessWideKeyAtomic:
    case Kernel::Svc::SvcId::SendSyncRequest:
    case Kernel::Svc::SvcId::SendSyncRequestWithUserBuffer:
    case Kernel::Svc::SvcId::WaitForAddress:
        return true;
    default:
        return false;
    }
}

bool NeedsPendingSvcReturn(const SavedThreadRecord& rec) {
    return static_cast<Kernel::ThreadState>(rec.state) == Kernel::ThreadState::Runnable &&
           rec.svc_valid != 0;
}

void ApplyPendingSvcReturn(const SavedThreadRecord& rec, Kernel::Svc::ThreadContext& ctx) {
    const auto svc_id = static_cast<Kernel::Svc::SvcId>(rec.svc_number);
    if (svc_id == Kernel::Svc::SvcId::SleepThread) {
        return;
    }
    ctx.r[0] = rec.wait_result;
    if (svc_id == Kernel::Svc::SvcId::WaitSynchronization) {
        if (rec.wait_result == Kernel::ResultSessionClosed.raw) {
            ctx.r[0] = 0;
        }
        ctx.r[1] = static_cast<u32>(rec.synced_index);
    }
    LOG_INFO(Core, "Save state: thread {:#x} returns from svc {:#x} with result {:#x}",
             rec.thread_id, rec.svc_number, rec.wait_result);
}

void PatchTimeoutArg(Kernel::Svc::SvcId svc_id, bool is_64bit, s64 remaining_ns,
                     std::array<u64, 8>& args) {
    const u64 u_remaining = static_cast<u64>(remaining_ns);
    if (is_64bit) {
        switch (svc_id) {
        case Kernel::Svc::SvcId::SleepThread:
            args[0] = u_remaining;
            break;
        case Kernel::Svc::SvcId::WaitSynchronization:
        case Kernel::Svc::SvcId::WaitForAddress:
        case Kernel::Svc::SvcId::WaitProcessWideKeyAtomic:
            args[3] = u_remaining;
            break;
        default:
            break;
        }
        return;
    }

    const u64 lo = u_remaining & 0xFFFFFFFFULL;
    const u64 hi = (u_remaining >> 32) & 0xFFFFFFFFULL;
    switch (svc_id) {
    case Kernel::Svc::SvcId::SleepThread:
        args[0] = lo;
        args[1] = hi;
        break;
    case Kernel::Svc::SvcId::WaitSynchronization:
        args[0] = lo;
        args[3] = hi;
        break;
    case Kernel::Svc::SvcId::WaitForAddress:
    case Kernel::Svc::SvcId::WaitProcessWideKeyAtomic:
        args[3] = lo;
        args[4] = hi;
        break;
    default:
        break;
    }
}

void PatchContextForSvcReexecution(bool is_64bit, const SavedThreadRecord& rec, s64 saved_global_tick,
                                   Kernel::Svc::ThreadContext& ctx) {
    LOG_INFO(Core,
             "Save state: thread {:#x} re-issues svc {:#x} ({}) at pc {:#x}: x0={:#x} x1={:#x} x2={:#x} "
             "x3={:#x}",
             rec.thread_id, rec.svc_number, WaitKindName(rec.wait_kind),
             ctx.pc - 4, rec.svc_args[0], rec.svc_args[1], rec.svc_args[2], rec.svc_args[3]);
    if (is_64bit) {
        ctx.pc -= 4;
    } else {
        constexpr u32 ThumbBit = 1U << 5;
        const u64 svc_size = (ctx.pstate & ThumbBit) != 0 ? 2 : 4;
        ctx.r[15] = static_cast<u32>(ctx.r[15] - svc_size);
        ctx.pc = ctx.r[15];
    }

    std::array<u64, 8> args = rec.svc_args;
    if (rec.abs_deadline_tick > 0) {
        const s64 remaining_ns = rec.abs_deadline_tick > saved_global_tick
                                     ? rec.abs_deadline_tick - saved_global_tick
                                     : s64{1};
        PatchTimeoutArg(static_cast<Kernel::Svc::SvcId>(rec.svc_number), is_64bit, remaining_ns,
                        args);
    }

    for (size_t i = 0; i < args.size(); ++i) {
        ctx.r[i] = is_64bit ? args[i] : static_cast<u32>(args[i]);
    }
}

void ApplyGuestSuspendMask(Kernel::KernelCore& kernel, Kernel::KThread* thread,
                           u32 suspend_request_mask) {
    for (const auto type : GuestSuspendTypes) {
        const bool want_suspended = (suspend_request_mask & SuspendBit(type)) != 0;
        const bool is_suspended = thread->IsSuspendRequested(type);
        if (want_suspended && !is_suspended) {
            thread->RequestSuspend(kernel, type);
        } else if (!want_suspended && is_suspended) {
            thread->Resume(kernel, type);
        }
    }
}

u64 EffectiveAllowedCoreMask(const Kernel::KProcess& process) {
    constexpr u64 low = (1ULL << Core::Hardware::NUM_CPU_CORES) - 1;
    const u64 process_mask = process.GetCoreMask();
    return process_mask | (process_mask & low) | ((process_mask >> Core::Hardware::NUM_CPU_CORES) & low);
}

s32 PickValidInitialCore(const Kernel::KProcess& process, u64 affinity_mask, s32 ideal_core) {
    const u64 raw_mask = process.GetCoreMask();
    const u64 valid_mask = affinity_mask & raw_mask;
    if (ideal_core >= 0 && ideal_core < static_cast<s32>(Core::Hardware::NumVirtualCores) &&
        ((1ULL << ideal_core) & valid_mask) != 0) {
        return ideal_core;
    }
    if (valid_mask != 0) {
        return static_cast<s32>(std::countr_zero(valid_mask));
    }
    if (raw_mask != 0) {
        return static_cast<s32>(std::countr_zero(raw_mask));
    }
    return process.GetIdealCoreId();
}

s32 PickValidTerminatedPriority(const Kernel::KProcess& process) {
    const u64 prio_mask = process.GetPriorityMask();
    if (prio_mask != 0) {
        return static_cast<s32>(std::countr_zero(prio_mask));
    }
    return Kernel::KThread::DefaultThreadPriority;
}

bool ValidateCoreAndAffinity(const Kernel::KProcess& process, const SavedThreadRecord& rec) {
    const u64 process_mask = EffectiveAllowedCoreMask(process);
    if (rec.virtual_affinity_mask == 0 || (rec.virtual_affinity_mask & ~process_mask) != 0) {
        return false;
    }
    if (rec.virtual_ideal_core_id == Kernel::Svc::IdealCoreDontCare) {
        return true;
    }
    return rec.virtual_ideal_core_id >= 0 &&
           rec.virtual_ideal_core_id < static_cast<s32>(Core::Hardware::NumVirtualCores) &&
           ((1ULL << rec.virtual_ideal_core_id) & rec.virtual_affinity_mask & process_mask) != 0;
}

bool ValidateReconcile(Kernel::KernelCore& kernel, Kernel::KProcess& process, u32 version,
                       const LoadContext& ctx, const KernelSnapshot& snapshot) {
    const u16 kthread_token = Kernel::KThread::GetStaticTypeObj().GetClassToken();
    const u64 live_plr = GetInteger(process.GetProcessLocalRegionAddress());
    if (version >= 2 && snapshot.plr_address != 0 && snapshot.plr_address != live_plr) {
        LOG_ERROR(Core, "Save state: process local region mismatch (saved {:#x}, current {:#x})",
                  snapshot.plr_address, live_plr);
        return false;
    }
    if (snapshot.saved_global_tick < 0) {
        LOG_ERROR(Core, "Save state: negative saved kernel tick {}", snapshot.saved_global_tick);
        return false;
    }

    std::unordered_map<u64, const SavedThreadRecord*> saved_by_id;
    saved_by_id.reserve(snapshot.threads.size());
    std::unordered_set<u64> seen_tls;
    seen_tls.reserve(snapshot.threads.size());

    for (const auto& rec : snapshot.threads) {
        if (rec.thread_id >= (std::numeric_limits<u64>::max)() - 1) {
            LOG_ERROR(Core, "Save state: thread id {:#x} exhausts kernel thread id allocation",
                      rec.thread_id);
            return false;
        }
        if (!saved_by_id.emplace(rec.thread_id, &rec).second) {
            LOG_ERROR(Core, "Save state: duplicate thread id {:#x} in kernel state",
                      rec.thread_id);
            return false;
        }
        if (version >= 2 && rec.tls_address == 0) {
            LOG_ERROR(Core, "Save state: user thread {:#x} has zero TLS address", rec.thread_id);
            return false;
        }
        if (rec.tls_address != 0) {
            if (!Common::IsAligned(rec.tls_address, Kernel::Svc::ThreadLocalRegionSize) ||
                rec.tls_address == live_plr) {
                LOG_ERROR(Core, "Save state: invalid TLS address {:#x} on thread {:#x}",
                          rec.tls_address, rec.thread_id);
                return false;
            }
            if (!seen_tls.insert(rec.tls_address).second) {
                LOG_ERROR(Core, "Save state: duplicate TLS address {:#x} in kernel state",
                          rec.tls_address);
                return false;
            }
            const u64 page_addr = Common::AlignDown(rec.tls_address, Kernel::PageSize);
            if (!process.GetPageTable().CanContain(page_addr, Kernel::PageSize,
                                                   Kernel::KMemoryState::ThreadLocal)) {
                LOG_ERROR(Core,
                          "Save state: TLS page {:#x} on thread {:#x} outside KernelMapRegion",
                          page_addr, rec.thread_id);
                return false;
            }
            Kernel::KMemoryInfo info{};
            Kernel::Svc::PageInfo page_info{};
            if (process.GetPageTable().QueryInfo(&info, &page_info, page_addr).IsError()) {
                LOG_ERROR(Core, "Save state: failed to query TLS page {:#x}", page_addr);
                return false;
            }
            const auto cur_svc = info.GetSvcState();
            if ((cur_svc != Kernel::Svc::MemoryState::Free &&
                 cur_svc != Kernel::Svc::MemoryState::ThreadLocal) ||
                info.GetAttribute() != Kernel::KMemoryAttribute::None) {
                LOG_ERROR(Core,
                          "Save state: TLS page {:#x} conflicts with current mapping (state={}, "
                          "attr={:#x})",
                          page_addr, static_cast<u32>(cur_svc),
                          static_cast<u32>(info.GetAttribute()));
                return false;
            }
        }
    }

    std::unordered_map<u32, const SavedHandleEntry*> saved_by_handle;
    saved_by_handle.reserve(snapshot.handles.size());
    std::unordered_map<u64, size_t> saved_handle_count_by_tid;
    std::unordered_set<u32> seen_handle_slots;
    seen_handle_slots.reserve(snapshot.handles.size());
    const auto& handle_table = process.GetHandleTable();
    for (const auto& entry : snapshot.handles) {
        if (!saved_by_handle.emplace(entry.handle, &entry).second) {
            LOG_ERROR(Core, "Save state: duplicate handle {:#x} in kernel state", entry.handle);
            return false;
        }
        if (!IsValidHandleEncoding(handle_table, entry.handle)) {
            LOG_ERROR(Core, "Save state: invalid handle {:#x} ({}) in kernel state", entry.handle,
                      entry.type_name);
            return false;
        }
        if (!seen_handle_slots.insert(entry.handle & 0x7FFFU).second) {
            LOG_ERROR(Core, "Save state: duplicate handle slot for handle {:#x} in kernel state",
                      entry.handle);
            return false;
        }
        if (entry.class_token == kthread_token) {
            ++saved_handle_count_by_tid[entry.thread_id];
        }
    }

    std::vector<SavedHandleEntry> current_handles;
    std::unordered_map<u64, Kernel::KThread*> current_by_id;
    std::unordered_map<u64, size_t> current_handle_count_by_tid;
    {
        Kernel::KScopedLightLock list_lk{process.GetListLock()};
        CaptureHandleTable(kernel, process, current_handles, nullptr);
        for (const auto& cur : current_handles) {
            if (cur.class_token == kthread_token) {
                ++current_handle_count_by_tid[cur.thread_id];
            }
        }
        for (auto& thread : process.GetThreadList()) {
            current_by_id.emplace(thread.GetThreadId(), &thread);
        }
        if (!ctx.fresh_boot) {
            Kernel::KScopedSchedulerLock sched_lk{kernel};
            for (const auto& [tid, thread] : current_by_id) {
                if (thread->GetState() != Kernel::ThreadState::Waiting) {
                    continue;
                }
                const auto& svc = thread->GetSvcEntrySnapshot();
                if (!svc.valid) {
                    continue;
                }
                const auto svc_id = static_cast<Kernel::Svc::SvcId>(svc.svc_number);
                if (svc_id == Kernel::Svc::SvcId::SendSyncRequest ||
                    svc_id == Kernel::Svc::SvcId::SendSyncRequestWithUserBuffer ||
                    svc_id == Kernel::Svc::SvcId::SendSyncRequestLight) {
                    LOG_ERROR(Core,
                              "Save state: same-boot load refused, thread {:#x} has a pending "
                              "IPC request (svc {:#x})",
                              tid, svc.svc_number);
                    return false;
                }
            }
        }
    }

    std::unordered_map<u32, const SavedHandleEntry*> current_by_handle;
    current_by_handle.reserve(current_handles.size());
    for (const auto& cur : current_handles) {
        current_by_handle.emplace(cur.handle, &cur);
    }

    if (ctx.fresh_boot) {
        if (current_by_id.size() != 1) {
            LOG_ERROR(Core,
                      "Save state: fresh-boot load requires exactly 1 unstarted main thread "
                      "(found {})",
                      current_by_id.size());
            return false;
        }
        const auto& [live_tid, live_main] = *current_by_id.begin();
        if (live_main->GetThreadType() != Kernel::ThreadType::User ||
            live_main->GetState() != Kernel::ThreadState::Initialized) {
            LOG_ERROR(Core,
                      "Save state: fresh-boot main thread {:#x} is not an unstarted user thread "
                      "(type={}, state={})",
                      live_tid, static_cast<u32>(live_main->GetThreadType()),
                      ThreadStateName(live_main->GetState()));
            return false;
        }
        if (snapshot.threads.empty()) {
            LOG_ERROR(Core, "Save state: fresh-boot snapshot has no saved threads");
            return false;
        }
        if (PageTableState::HasPendingSharedBlocks() && !ServiceInventory::HasValidated()) {
            LOG_ERROR(Core,
                      "Save state: PMAP deferred Shared blocks require a valid SVCI v2 section");
            return false;
        }
    }

    auto is_recreatable_current_handle = [&](const SavedHandleEntry& cur) {
        if (cur.class_token != kthread_token) {
            return false;
        }
        const auto tid_it = saved_by_id.find(cur.thread_id);
        if (tid_it == saved_by_id.end()) {
            return true;
        }
        const auto cur_t_it = current_by_id.find(cur.thread_id);
        if (cur_t_it != current_by_id.end()) {
            const auto cur_state = cur_t_it->second->GetState();
            const auto saved_state = static_cast<Kernel::ThreadState>(tid_it->second->state);
            if (NeedsThreadReplacement(cur_state, saved_state, ctx.fresh_boot)) {
                return true;
            }
        }
        return false;
    };

    for (const auto& entry : snapshot.handles) {
        const auto it = current_by_handle.find(entry.handle);
        if (it == current_by_handle.end() || is_recreatable_current_handle(*it->second)) {
            if (entry.class_token != kthread_token) {
                if (ctx.fresh_boot &&
                    ServiceInventory::HasValidatedHandle(entry.handle, entry.class_token,
                                                           entry.type_name)) {
                    continue;
                }
                LOG_ERROR(Core,
                          "Save state: missing {} handle {:#x} from current handle table (cannot "
                          "recreate non-thread kernel objects)",
                          entry.type_name, entry.handle);
                return false;
            }
            if (!saved_by_id.contains(entry.thread_id)) {
                LOG_ERROR(Core,
                          "Save state: missing KThread handle {:#x} refers to thread {:#x} not in "
                          "saved process thread list",
                          entry.handle, entry.thread_id);
                return false;
            }
            continue;
        }

        const SavedHandleEntry& cur = *it->second;
        if (entry.class_token != cur.class_token || entry.type_name != cur.type_name) {
            LOG_ERROR(Core,
                      "Save state: handle {:#x} type mismatch (saved {} token={:#x}, current {} "
                      "token={:#x})",
                      entry.handle, entry.type_name, entry.class_token, cur.type_name,
                      cur.class_token);
            return false;
        }
        if (entry.class_token == kthread_token) {
            if (entry.thread_id != cur.thread_id) {
                LOG_ERROR(Core,
                          "Save state: thread handle {:#x} refers to different thread (saved "
                          "{:#x}, current {:#x})",
                          entry.handle, entry.thread_id, cur.thread_id);
                return false;
            }
        } else if (version >= 2 && entry.object_ptr != 0 && entry.object_ptr != cur.object_ptr) {
            LOG_ERROR(Core,
                      "Save state: handle {:#x} ({}) refers to a different object instance",
                      entry.handle, entry.type_name);
            return false;
        }
    }

    const bool has_cpu_threads = CpuState::HasValidatedThreads();
    std::unordered_set<u64> tls_needed_by_created;
    size_t threads_to_create = 0;
    size_t destroyable_threads_to_remove = 0;

    auto expected_removable_refs = [&](const Kernel::KThread* thread) {
        const auto cur_state = thread->GetState();
        const size_t handle_refs = current_handle_count_by_tid[thread->GetThreadId()];
        return handle_refs + (IsRunningLifecycleState(cur_state) ? 1 : 0);
    };

    auto check_removable_refs = [&](const Kernel::KThread* thread, std::string_view role) {
        const size_t expected_refs = expected_removable_refs(thread);
        if (thread->GetReferenceCount() > expected_refs) {
            LOG_ERROR(Core,
                      "Save state: {} thread {:#x} has external references (ref_count={}, "
                      "expected={})",
                      role, thread->GetThreadId(), thread->GetReferenceCount(), expected_refs);
            return false;
        }
        return true;
    };

    for (const auto& rec : snapshot.threads) {
        const auto saved_state = static_cast<Kernel::ThreadState>(rec.state);
        if (!IsValidThreadState(saved_state)) {
            LOG_ERROR(Core, "Save state: invalid saved state {:#x} on thread {:#x}", rec.state,
                      rec.thread_id);
            return false;
        }
        if (version >= 2 && rec.thread_type != static_cast<u32>(Kernel::ThreadType::User)) {
            LOG_ERROR(Core, "Save state: non-user thread {:#x} (type={}) is not supported",
                      rec.thread_id, rec.thread_type);
            return false;
        }

        if (NeedsPendingSvcReturn(rec)) {
            if (version < 3) {
                LOG_ERROR(Core,
                          "Save state: thread {:#x} was inside svc {:#x}; KRNL v{} lacks its "
                          "result, please re-save",
                          rec.thread_id, rec.svc_number, version);
                return false;
            }
            if (!IsPendingSvcReturnSupported(rec.svc_number)) {
                LOG_ERROR(Core,
                          "Save state: thread {:#x} woke inside svc {:#x}, whose return registers "
                          "can't be restored",
                          rec.thread_id, rec.svc_number);
                return false;
            }
        }

        if (saved_state == Kernel::ThreadState::Waiting) {
            if (rec.wait_is_idempotent == 0) {
                LOG_ERROR(Core,
                          "Save state: non-idempotent wait kind {} on thread {:#x} "
                          "(svc_valid={}, svc={:#x}, debug_reason={})",
                          WaitKindName(rec.wait_kind), rec.thread_id, rec.svc_valid != 0,
                          rec.svc_number, rec.debug_wait_reason);
                return false;
            }
            if (rec.svc_valid == 0) {
                LOG_ERROR(Core,
                          "Save state: idempotent wait kind {} on thread {:#x} lacks SVC "
                          "entry snapshot",
                          WaitKindName(rec.wait_kind), rec.thread_id);
                return false;
            }
            const auto svc_id = static_cast<Kernel::Svc::SvcId>(rec.svc_number);
            if (svc_id == Kernel::Svc::SvcId::WaitProcessWideKeyAtomic) {
                if (version < 4) {
                    LOG_ERROR(Core,
                              "Save state: thread {:#x} waits in svc {:#x}; KRNL v{} lacks "
                              "condition-variable wait phase, please re-save",
                              rec.thread_id, rec.svc_number, version);
                    return false;
                }
                if (rec.wait_in_condvar_tree != 1) {
                    LOG_ERROR(Core,
                              "Save state: thread {:#x} is not in condition-variable wait phase "
                              "for svc {:#x}",
                              rec.thread_id, rec.svc_number);
                    return false;
                }
            }
            const Kernel::KThread::SvcEntrySnapshot saved_svc{
                .svc_number = rec.svc_number,
                .args = rec.svc_args,
                .valid = true,
            };
            const auto [expected_kind, expected_idempotent] =
                ClassifyWait(saved_state, saved_svc, rec.wait_in_condvar_tree == 1);
            if (static_cast<WaitKind>(rec.wait_kind) != expected_kind || !expected_idempotent) {
                LOG_ERROR(Core,
                          "Save state: thread {:#x} wait record disagrees with capture policy "
                          "(saved kind={}, expected kind={}, svc={:#x}, idempotent={})",
                          rec.thread_id, WaitKindName(rec.wait_kind),
                          WaitKindName(static_cast<u8>(expected_kind)), rec.svc_number,
                          expected_idempotent);
                return false;
            }
        }

        if (saved_state != Kernel::ThreadState::Terminated &&
            !ValidateCoreAndAffinity(process, rec)) {
            LOG_ERROR(Core,
                      "Save state: thread {:#x} core/affinity (core={}, mask={:#x}) is "
                      "invalid for process",
                      rec.thread_id, rec.virtual_ideal_core_id, rec.virtual_affinity_mask);
            return false;
        }

        if (has_cpu_threads && !CpuState::HasValidatedThread(rec.thread_id)) {
            LOG_ERROR(Core, "Save state: thread {:#x} in KRNL lacks a CPU context in CPUS",
                      rec.thread_id);
            return false;
        }

        const auto cur_it = current_by_id.find(rec.thread_id);
        bool needs_create = false;
        if (cur_it != current_by_id.end()) {
            const Kernel::KThread* cur_thread = cur_it->second;
            if (cur_thread->GetThreadType() != Kernel::ThreadType::User) {
                LOG_ERROR(Core, "Save state: live thread {:#x} is not a user thread",
                          rec.thread_id);
                return false;
            }
            const u64 cur_tls = GetInteger(cur_thread->GetTlsAddress());
            if (rec.tls_address != cur_tls) {
                LOG_ERROR(Core,
                          "Save state: thread {:#x} TLS address differs (saved {:#x}, current "
                          "{:#x})",
                          rec.thread_id, rec.tls_address, cur_tls);
                return false;
            }
            const auto cur_state = cur_thread->GetState();
            if (saved_state == Kernel::ThreadState::Terminated &&
                cur_state != Kernel::ThreadState::Terminated &&
                !NeedsThreadReplacement(cur_state, saved_state, ctx.fresh_boot)) {
                LOG_ERROR(Core,
                          "Save state: thread {:#x} termination state mismatch (saved {}, "
                          "current {})",
                          rec.thread_id, ThreadStateName(saved_state), ThreadStateName(cur_state));
                return false;
            }
            if (NeedsThreadReplacement(cur_state, saved_state, ctx.fresh_boot)) {
                if (!check_removable_refs(cur_thread, "replaced")) {
                    return false;
                }
                ++destroyable_threads_to_remove;
                needs_create = true;
            }
        } else {
            needs_create = true;
        }

        if (needs_create) {
            if (version < 2) {
                LOG_ERROR(Core,
                          "Save state: cannot recreate thread {:#x} from v1 KRNL snapshot",
                          rec.thread_id);
                return false;
            }
            if (saved_state == Kernel::ThreadState::Initialized &&
                saved_handle_count_by_tid[rec.thread_id] == 0) {
                LOG_ERROR(Core,
                          "Save state: Initialized thread {:#x} has no saved handle to keep it "
                          "alive",
                          rec.thread_id);
                return false;
            }
            if (saved_state != Kernel::ThreadState::Terminated) {
                if (rec.base_priority < Kernel::Svc::HighestThreadPriority ||
                    rec.base_priority > Kernel::Svc::LowestThreadPriority ||
                    !process.CheckThreadPriority(rec.base_priority)) {
                    LOG_ERROR(Core,
                              "Save state: thread {:#x} saved base priority {} is not permitted",
                              rec.thread_id, rec.base_priority);
                    return false;
                }
            }
            if (rec.tls_address != 0) {
                tls_needed_by_created.insert(rec.tls_address);
            }
            ++threads_to_create;
        }
    }

    for (const auto& [tid, thread] : current_by_id) {
        if (saved_by_id.contains(tid)) {
            continue;
        }
        if (thread->GetThreadType() != Kernel::ThreadType::User) {
            LOG_ERROR(Core, "Save state: extra thread {:#x} is not a user thread", tid);
            return false;
        }
        const u64 cur_tls = GetInteger(thread->GetTlsAddress());
        if (cur_tls != 0 && tls_needed_by_created.contains(cur_tls) &&
            !check_removable_refs(thread, "extra")) {
            return false;
        }
        if (thread->GetReferenceCount() <= expected_removable_refs(thread)) {
            ++destroyable_threads_to_remove;
        }
    }

    if (const auto* res_limit = process.GetResourceLimit(); res_limit != nullptr) {
        const s64 free_value = res_limit->GetFreeValue(Kernel::LimitableResource::ThreadCountMax);
        const s64 limit_value = res_limit->GetLimitValue(Kernel::LimitableResource::ThreadCountMax);
        if (static_cast<s64>(threads_to_create) >
            free_value + static_cast<s64>(destroyable_threads_to_remove)) {
            LOG_ERROR(Core,
                      "Save state: insufficient ThreadCountMax capacity (need {}, free={}, "
                      "destroyable={})",
                      threads_to_create, free_value, destroyable_threads_to_remove);
            return false;
        }
        if (static_cast<s64>(snapshot.threads.size()) > limit_value) {
            LOG_ERROR(Core,
                      "Save state: ThreadCountMax limit {} cannot accommodate {} saved threads",
                      limit_value, snapshot.threads.size());
            return false;
        }
    }

    return true;
}

}

u64 FindThreadNotReadyToSave(Core::System& system) {
    auto* process = system.ApplicationProcess();
    if (process == nullptr) {
        return 0;
    }
    auto& kernel = system.Kernel();
    Kernel::KScopedLightLock list_lk{process->GetListLock()};
    Kernel::KScopedSchedulerLock sched_lk{kernel};
    for (auto& thread : process->GetThreadList()) {
        const auto& svc = thread.GetSvcEntrySnapshot();
        const auto [wait_kind, idempotent] =
            ClassifyWait(thread.GetState(), svc, thread.IsWaitingForConditionVariable());
        if (wait_kind == WaitKind::WaitProcessWideKeyAtomic && !idempotent) {
            return thread.GetThreadId();
        }
        if (thread.GetState() == Kernel::ThreadState::Runnable && svc.valid &&
            !IsPendingSvcReturnSupported(svc.svc_number)) {
            return thread.GetThreadId();
        }
    }
    return 0;
}

void LogGuestThreads(Core::System& system) {
    auto* process = system.ApplicationProcess();
    if (process == nullptr) {
        return;
    }
    auto& kernel = system.Kernel();
    LOG_INFO(Core, "Thread dump: guest counter {} ({:.6f} s at 19.2 MHz), host clock {} ns",
             system.CoreTiming().GetClockTicks(),
             static_cast<double>(system.CoreTiming().GetClockTicks()) / 19'200'000.0,
             Common::g_wall_clock.GetTimeNS().count());
    Kernel::KScopedLightLock list_lk{process->GetListLock()};
    Kernel::KScopedSchedulerLock sched_lk{kernel};
    for (auto& thread : process->GetThreadList()) {
        const auto& svc = thread.GetSvcEntrySnapshot();
        const auto [wait_kind, idempotent] =
            ClassifyWait(thread.GetState(), svc, thread.IsWaitingForConditionVariable());
        const auto& ctx = thread.GetContext();
        std::string key_word;
        if (wait_kind == WaitKind::WaitProcessWideKeyAtomic && svc.valid) {
            key_word = fmt::format(" cvkey[{:#x}]={:#x} mutex[{:#x}]={:#x}", svc.args[1],
                                   process->GetMemory().Read32(svc.args[1]), svc.args[0],
                                   process->GetMemory().Read32(svc.args[0]));
        }
        if (thread.GetState() == Kernel::ThreadState::Runnable &&
            process->GetMemory().IsValidVirtualAddressRange(ctx.pc - 32, 64)) {
            std::array<u32, 16> code{};
            for (size_t i = 0; i < code.size(); ++i) {
                code[i] = process->GetMemory().Read32(ctx.pc - 32 + i * 4);
            }
            key_word += fmt::format(" x2 {:#x} x3 {:#x} x4 {:#x} x8 {:#x} x9 {:#x} code@pc-32 {:08x}",
                                    ctx.r[2], ctx.r[3], ctx.r[4], ctx.r[8], ctx.r[9],
                                    fmt::join(code, " "));
        }
        LOG_INFO(Core,
                 "Thread dump: {:#x} state {} prio {} core {} mask {:#x} pc {:#x} lr {:#x} sp {:#x} wait {} "
                 "svc {:#x}{} x0 {:#x} x1 {:#x} d8 {} d9 {} d10 {}{}",
                 thread.GetThreadId(), static_cast<u32>(thread.GetState()), thread.GetPriority(),
                 thread.GetActiveCore(), thread.GetAffinityMask().GetAffinityMask(), ctx.pc, ctx.lr, ctx.sp, WaitKindName(static_cast<u8>(wait_kind)),
                 svc.svc_number, svc.valid ? "" : " (none)", ctx.r[0], ctx.r[1],
                 std::bit_cast<double>(static_cast<u64>(ctx.v[8][0])),
                 std::bit_cast<double>(static_cast<u64>(ctx.v[9][0])),
                 std::bit_cast<double>(static_cast<u64>(ctx.v[10][0])), key_word);
    }
}

static u64 FindDummyThread(Kernel::KProcess& process) {
    Kernel::KScopedLightLock list_lk{process.GetListLock()};
    for (auto& thread : process.GetThreadList()) {
        if (thread.IsDummyThread()) {
            return thread.GetThreadId();
        }
    }
    return 0;
}

Result Save(Core::System& system, Archive& ar) {
    auto* process = system.ApplicationProcess();
    if (process == nullptr) {
        return Result::NoApplication;
    }
    auto& kernel = system.Kernel();

    if (const u64 dummy = FindDummyThread(*process); dummy != 0) {
        LOG_WARNING(Core, "Save state: refusing, host thread {:#x} is in the application's "
                          "thread list", dummy);
        return Result::Unsupported;
    }

    KernelSnapshot snapshot{};
    snapshot.program_id = process->GetProgramId();
    snapshot.is_64bit = process->Is64Bit() ? 1 : 0;
    snapshot.plr_address = GetInteger(process->GetProcessLocalRegionAddress());

    if (snapshot.plr_address != 0 &&
        !process->GetMemory().ReadBlock(snapshot.plr_address, snapshot.plr_bytes.data(),
                                        snapshot.plr_bytes.size())) {
        LOG_ERROR(Core, "Save state: failed to read process local region {:#x}",
                  snapshot.plr_address);
        return Result::Corrupt;
    }

    std::unordered_map<u64, std::vector<u32>> handles_by_thread_id;
    {
        Kernel::KScopedLightLock list_lk{process->GetListLock()};
        CaptureHandleTable(kernel, *process, snapshot.handles, &handles_by_thread_id);

        Kernel::KScopedSchedulerLock sched_lk{kernel};
        snapshot.saved_global_tick = kernel.HardwareTimer().GetTick();

        for (auto& thread : process->GetThreadList()) {
            const u64 tid = thread.GetThreadId();
            const auto state = thread.GetState();
            const auto raw_state = thread.GetRawState();
            const auto& svc = thread.GetSvcEntrySnapshot();
            if (thread.TakeCvWaitRestorePending()) {
                thread.SetCvWaitRestorePending(true);
                LOG_WARNING(Core,
                            "Save state: refusing, thread {:#x} has a pending condition-variable "
                            "wait replay",
                            tid);
                return Result::Unsupported;
            }
            const auto [wait_kind, wait_is_idempotent] =
                ClassifyWait(state, svc, thread.IsWaitingForConditionVariable());
            if (wait_kind == WaitKind::WaitProcessWideKeyAtomic && !wait_is_idempotent) {
                LOG_WARNING(Core,
                            "Save state: thread {:#x} was signalled and waits for its mutex "
                            "inside svc 0x1c; a load of this state will refuse",
                            tid);
            }
            if (state == Kernel::ThreadState::Waiting && (!wait_is_idempotent || !svc.valid)) {
                LOG_WARNING(Core, "Save state: refusing, thread {:#x} waits in {} (svc {:#x})",
                            tid, WaitKindName(static_cast<u8>(wait_kind)), svc.svc_number);
                return Result::Unsupported;
            }
            if (state == Kernel::ThreadState::Runnable && svc.valid &&
                !IsPendingSvcReturnSupported(svc.svc_number)) {
                LOG_WARNING(Core, "Save state: refusing, thread {:#x} is inside svc {:#x}", tid,
                            svc.svc_number);
                return Result::Unsupported;
            }

            s32 v_ideal_core = 0;
            u64 v_affinity = 0;
            thread.GetCoreMask(kernel, &v_ideal_core, &v_affinity);

            s32 p_ideal_core = 0;
            u64 p_affinity = 0;
            thread.GetPhysicalCoreMask(kernel, &p_ideal_core, &p_affinity);

            u32 suspend_request_mask = 0;
            for (const auto type : GuestSuspendTypes) {
                if (thread.IsSuspendRequested(type)) {
                    suspend_request_mask |= SuspendBit(type);
                }
            }

            SavedThreadRecord rec{
                .thread_id = tid,
                .state = static_cast<u16>(state),
                .raw_state = static_cast<u16>(raw_state),
                .priority = thread.GetPriority(),
                .base_priority = thread.GetBasePriority(),
                .virtual_ideal_core_id = v_ideal_core,
                .virtual_affinity_mask = v_affinity,
                .physical_ideal_core_id = p_ideal_core,
                .physical_affinity_mask = p_affinity,
                .active_core = thread.GetActiveCore(),
                .current_core = thread.GetCurrentCore(),
                .suspend_flags = thread.GetSuspendFlags() &
                                 ~static_cast<u32>(Kernel::ThreadState::SystemSuspended),
                .suspend_request_mask = suspend_request_mask,
                .tls_address = GetInteger(thread.GetTlsAddress()),
                .debug_wait_reason = static_cast<u32>(thread.GetWaitReasonForDebugging()),
                .wait_kind = static_cast<u8>(wait_kind),
                .wait_is_idempotent = static_cast<u8>(wait_is_idempotent ? 1 : 0),
                .abs_deadline_tick = thread.GetTime(),
                .svc_valid = static_cast<u8>(svc.valid ? 1 : 0),
                .svc_number = svc.svc_number,
                .svc_args = svc.args,
                .thread_type = static_cast<u32>(thread.GetThreadType()),
                .stack_top = GetInteger(thread.GetUserStackTop()),
                .argument = static_cast<u64>(thread.GetArgument()),
                .wait_result = thread.GetWaitResult().raw,
                .synced_index = thread.GetSyncedIndex(),
                .wait_in_condvar_tree =
                    static_cast<u8>(thread.IsWaitingForConditionVariable() ? 1 : 0),
            };
            if (rec.tls_address != 0 &&
                !process->GetMemory().ReadBlock(rec.tls_address, rec.tls_bytes.data(),
                                                rec.tls_bytes.size())) {
                LOG_ERROR(Core, "Save state: failed to read TLS region {:#x} for thread {:#x}",
                          rec.tls_address, tid);
                return Result::Corrupt;
            }
            if (const auto it = handles_by_thread_id.find(tid); it != handles_by_thread_id.end()) {
                rec.handles = it->second;
            }
            snapshot.threads.push_back(std::move(rec));
        }
    }

    std::sort(snapshot.threads.begin(), snapshot.threads.end(),
              [](const SavedThreadRecord& lhs, const SavedThreadRecord& rhs) {
                  return lhs.thread_id < rhs.thread_id;
              });

    const Result res = SerializeSnapshot(ar, snapshot, Version);
    if (res == Result::Success) {
        LOG_INFO(Core, "Save state: {} kernel handles, {} threads (tick={})",
                 snapshot.handles.size(), snapshot.threads.size(), snapshot.saved_global_tick);
    }
    return res;
}

Result Load(Core::System& system, Archive& ar, u32 version, const LoadContext& ctx) {
    auto* process = system.ApplicationProcess();
    if (process == nullptr) {
        return Result::NoApplication;
    }
    auto& kernel = system.Kernel();

    KernelSnapshot snapshot{};
    if (const Result res = SerializeSnapshot(ar, snapshot, version); res != Result::Success) {
        return res;
    }
    if (snapshot.program_id != process->GetProgramId()) {
        return Result::ProgramMismatch;
    }
    const bool is_64bit = process->Is64Bit();
    if (snapshot.is_64bit != (is_64bit ? 1 : 0)) {
        LOG_ERROR(Core, "Save state: kernel process bitness mismatch");
        return Result::LayoutMismatch;
    }

    if (ctx.phase == LoadPhase::Validate) {
        return ValidateReconcile(kernel, *process, version, ctx, snapshot) ? Result::Success
                                                                           : Result::LayoutMismatch;
    }

    SCOPE_EXIT {
        CpuState::ClearSavedThreadContexts();
    };

    if (const u64 dummy = FindDummyThread(*process); dummy != 0) {
        LOG_ERROR(Core, "Save state: host thread {:#x} is in the application's thread list; "
                        "KRNL can't restore around it", dummy);
        return Result::LayoutMismatch;
    }

    const u16 kthread_token = Kernel::KThread::GetStaticTypeObj().GetClassToken();

    std::unordered_map<u64, const SavedThreadRecord*> saved_by_id;
    saved_by_id.reserve(snapshot.threads.size());
    bool has_saved_running_thread = false;
    for (const auto& rec : snapshot.threads) {
        saved_by_id.emplace(rec.thread_id, &rec);
        const auto saved_state = static_cast<Kernel::ThreadState>(rec.state);
        if (IsRunningLifecycleState(saved_state)) {
            has_saved_running_thread = true;
        }
    }

    std::unordered_map<u32, const SavedHandleEntry*> saved_by_handle;
    saved_by_handle.reserve(snapshot.handles.size());
    for (const auto& entry : snapshot.handles) {
        saved_by_handle.emplace(entry.handle, &entry);
    }

    struct SurvivingThread {
        const SavedThreadRecord* rec{};
        Kernel::KScopedAutoObject<Kernel::KThread> thread;
    };

    std::vector<SurvivingThread> surviving;
    std::unordered_map<u64, Kernel::KThread*> surviving_by_id;
    std::vector<Kernel::KScopedAutoObject<Kernel::KThread>> threads_to_remove;
    std::vector<const SavedThreadRecord*> threads_to_create;
    std::unordered_set<u64> removed_tids;
    std::unordered_set<u64> replaced_tids;
    std::vector<u32> handles_to_close;
    std::vector<const SavedHandleEntry*> handles_to_register;

    {
        Kernel::KScopedLightLock list_lk{process->GetListLock()};

        std::vector<SavedHandleEntry> current_handles;
        CaptureHandleTable(kernel, *process, current_handles, nullptr);

        std::unordered_map<u32, const SavedHandleEntry*> current_by_handle;
        current_by_handle.reserve(current_handles.size());
        for (const auto& cur : current_handles) {
            current_by_handle.emplace(cur.handle, &cur);
        }

        std::unordered_set<u64> live_tids;
        for (auto& thread : process->GetThreadList()) {
            const u64 tid = thread.GetThreadId();
            live_tids.insert(tid);
            const auto it = saved_by_id.find(tid);
            if (it == saved_by_id.end()) {
                removed_tids.insert(tid);
                threads_to_remove.emplace_back(kernel, &thread);
                continue;
            }
            const auto saved_state = static_cast<Kernel::ThreadState>(it->second->state);
            if (NeedsThreadReplacement(thread.GetState(), saved_state, ctx.fresh_boot)) {
                threads_to_remove.emplace_back(kernel, &thread);
                replaced_tids.insert(tid);
                threads_to_create.push_back(it->second);
                continue;
            }
            surviving_by_id.emplace(tid, &thread);
            surviving.push_back(SurvivingThread{
                .rec = it->second,
                .thread = Kernel::KScopedAutoObject<Kernel::KThread>{kernel, &thread},
            });
        }

        for (const auto& rec : snapshot.threads) {
            if (!live_tids.contains(rec.thread_id)) {
                threads_to_create.push_back(&rec);
            }
        }

        auto is_vacated_handle = [&](const SavedHandleEntry& cur) {
            return cur.class_token == kthread_token &&
                   (removed_tids.contains(cur.thread_id) || replaced_tids.contains(cur.thread_id));
        };

        for (const auto& cur : current_handles) {
            if (!saved_by_handle.contains(cur.handle) || is_vacated_handle(cur)) {
                handles_to_close.push_back(cur.handle);
            }
        }

        for (const auto& entry : snapshot.handles) {
            const auto cur_it = current_by_handle.find(entry.handle);
            if (cur_it == current_by_handle.end() || is_vacated_handle(*cur_it->second)) {
                handles_to_register.push_back(&entry);
            }
        }
    }

    if (has_saved_running_thread) {
        process->IncrementRunningThreadCount(kernel);
    }

    LOG_INFO(Core, "Save state: KRNL apply step 1 (terminate/close)");
    {
        Kernel::KScopedSchedulerLock sched_lk{kernel};
        process->GetConditionVariableForSaveState().BeginSaveStateRestore();
    }
    for (auto& ref : threads_to_remove) {
        ref->TerminateForSaveState(kernel);
    }
    for (const u32 handle : handles_to_close) {
        if (!process->GetHandleTable().Remove(kernel, handle)) {
            LOG_WARNING(Core, "Save state: failed to close extra handle {:#x}", handle);
        }
    }
    const size_t removed_count = threads_to_remove.size();
    threads_to_remove.clear();

    std::vector<Kernel::KThread*> threads_to_start;
    const bool keep_system_suspended = system.IsPaused();

    LOG_INFO(Core, "Save state: KRNL apply step 2 (surviving threads)");
    for (auto& item : surviving) {
        const auto& rec = *item.rec;
        Kernel::KThread* thread = item.thread.GetPointerUnsafe();

        const auto saved_state = static_cast<Kernel::ThreadState>(rec.state);
        if (saved_state != Kernel::ThreadState::Terminated) {
            s32 cur_ideal_core = 0;
            u64 cur_affinity_mask = 0;
            thread->GetCoreMask(kernel, &cur_ideal_core, &cur_affinity_mask);
            if (cur_ideal_core != rec.virtual_ideal_core_id ||
                cur_affinity_mask != rec.virtual_affinity_mask) {
                if (rec.virtual_affinity_mask == 0) {
                    LOG_ERROR(Core, "Save state: zero virtual affinity mask on thread {:#x}",
                              rec.thread_id);
                    if (has_saved_running_thread) {
                        process->DecrementRunningThreadCount(kernel);
                    }
                    return Result::LayoutMismatch;
                }
                const ::Result res = thread->SetCoreMask(kernel, rec.virtual_ideal_core_id,
                                                         rec.virtual_affinity_mask);
                if (res.IsError()) {
                    LOG_ERROR(Core, "Save state: SetCoreMask failed on thread {:#x} ({:#x})",
                              rec.thread_id, res.raw);
                    if (has_saved_running_thread) {
                        process->DecrementRunningThreadCount(kernel);
                    }
                    return Result::LayoutMismatch;
                }
            }
        }

        if (thread->GetState() == Kernel::ThreadState::Initialized &&
            IsRunningLifecycleState(saved_state)) {
            if (keep_system_suspended) {
                thread->RequestSuspend(kernel, Kernel::SuspendType::System);
            }
            threads_to_start.push_back(thread);
        }
    }

    {
        Kernel::KScopedSchedulerLock sched_lk{kernel};
        for (auto& item : surviving) {
            const auto& rec = *item.rec;
            Kernel::KThread* thread = item.thread.GetPointerUnsafe();

            const auto saved_state = static_cast<Kernel::ThreadState>(rec.state);
            const auto cur_state = thread->GetState();
            thread->SetCvWaitRestorePending(false);

            if (saved_state == Kernel::ThreadState::Waiting) {
                if (cur_state == Kernel::ThreadState::Waiting) {
                    thread->CancelWait(kernel, Kernel::ResultCancelled, true);
                }
                thread->ClearWaitCancelled();

                PatchContextForSvcReexecution(is_64bit, rec, snapshot.saved_global_tick,
                                              thread->GetContext());
                thread->SetCvWaitRestorePending(static_cast<WaitKind>(rec.wait_kind) ==
                                                WaitKind::WaitProcessWideKeyAtomic);
                if (static_cast<WaitKind>(rec.wait_kind) == WaitKind::WaitProcessWideKeyAtomic) {
                    process->GetConditionVariableForSaveState().AddSaveStateRestoreWaiter(
                        is_64bit ? rec.svc_args[1] : static_cast<u32>(rec.svc_args[1]),
                        rec.thread_id, rec.priority);
                }

                for (size_t core = 0; core < Core::Hardware::NUM_CPU_CORES; ++core) {
                    if (kernel.Scheduler(core).GetSchedulerCurrentThread() == thread) {
                        kernel.PhysicalCore(core).LoadContext(thread);
                        break;
                    }
                }
            } else if (saved_state == Kernel::ThreadState::Runnable) {
                if (cur_state == Kernel::ThreadState::Waiting) {
                    thread->CancelWait(kernel, Kernel::ResultCancelled, true);
                    thread->ClearWaitCancelled();
                }
                if (NeedsPendingSvcReturn(rec) &&
                    (!ctx.fresh_boot || !thread->GetSvcEntrySnapshot().valid)) {
                    ApplyPendingSvcReturn(rec, thread->GetContext());
                    for (size_t core = 0; core < Core::Hardware::NUM_CPU_CORES; ++core) {
                        if (kernel.Scheduler(core).GetSchedulerCurrentThread() == thread) {
                            kernel.PhysicalCore(core).LoadContext(thread);
                            break;
                        }
                    }
                }
            }

            if (thread->GetSvcEntrySnapshot().valid) {
                const auto& thread_ctx = thread->GetContext();
                std::array<u64, 8> regs{};
                for (size_t r = 0; r < regs.size(); ++r) {
                    regs[r] = thread_ctx.r[r];
                }
                thread->SetSvcReturnOverride(regs);
            }

            if (saved_state != Kernel::ThreadState::Terminated &&
                thread->GetBasePriority() != rec.base_priority) {
                if (Kernel::Svc::HighestThreadPriority <= rec.base_priority &&
                    rec.base_priority <= Kernel::Svc::LowestThreadPriority) {
                    thread->SetBasePriority(kernel, rec.base_priority);
                } else {
                    LOG_WARNING(Core,
                                "Save state: thread {:#x} saved base priority {} out of user range",
                                rec.thread_id, rec.base_priority);
                }
            }

            if (saved_state != Kernel::ThreadState::Terminated) {
                ApplyGuestSuspendMask(kernel, thread, rec.suspend_request_mask);
            }
        }
    }

    if (version >= 2) {
        if (snapshot.plr_address != 0) {
            process->GetMemory().WriteBlock(snapshot.plr_address, snapshot.plr_bytes.data(),
                                            snapshot.plr_bytes.size());
        }
        for (const auto& item : surviving) {
            const auto& rec = *item.rec;
            if (rec.tls_address == 0) {
                LOG_ERROR(Core, "Save state: user thread {:#x} has zero TLS address",
                          rec.thread_id);
                if (has_saved_running_thread) {
                    process->DecrementRunningThreadCount(kernel);
                }
                return Result::Corrupt;
            }
            process->GetMemory().WriteBlock(rec.tls_address, rec.tls_bytes.data(),
                                            rec.tls_bytes.size());
        }
    }

    LOG_INFO(Core, "Save state: KRNL apply step 3 (recreate threads)");
    std::vector<Kernel::KScopedAutoObject<Kernel::KThread>> recreated_refs;
    recreated_refs.reserve(threads_to_create.size());
    std::unordered_map<u64, Kernel::KThread*> recreated_by_id;
    recreated_by_id.reserve(threads_to_create.size());

    for (const auto* rec_ptr : threads_to_create) {
        const auto& rec = *rec_ptr;
        const auto saved_state = static_cast<Kernel::ThreadState>(rec.state);
        const bool is_terminated = (saved_state == Kernel::ThreadState::Terminated);

        Kernel::KScopedResourceReservation thread_reservation(
            kernel, process, Kernel::LimitableResource::ThreadCountMax, 1);
        if (!thread_reservation.Succeeded()) {
            LOG_ERROR(Core, "Save state: ThreadCountMax reservation failed for thread {:#x}",
                      rec.thread_id);
            if (has_saved_running_thread) {
                process->DecrementRunningThreadCount(kernel);
            }
            return Result::LayoutMismatch;
        }

        Kernel::KThread* raw_thread = Kernel::KThread::Create(kernel);
        if (raw_thread == nullptr) {
            LOG_ERROR(Core, "Save state: KThread::Create failed for thread {:#x}", rec.thread_id);
            if (has_saved_running_thread) {
                process->DecrementRunningThreadCount(kernel);
            }
            return Result::LayoutMismatch;
        }
        Kernel::KScopedAutoObject<Kernel::KThread> thread_ref{kernel, raw_thread};
        raw_thread->Close(kernel);

        const s32 init_core =
            is_terminated
                ? process->GetIdealCoreId()
                : PickValidInitialCore(*process, rec.virtual_affinity_mask,
                                       rec.virtual_ideal_core_id);
        const s32 init_prio =
            is_terminated ? PickValidTerminatedPriority(*process) : rec.base_priority;

        const ::Result init_res = Kernel::KThread::InitializeRestoredUserThread(
            system, raw_thread, static_cast<uintptr_t>(rec.argument), rec.stack_top, init_prio,
            init_core, process, rec.thread_id, rec.tls_address, is_terminated);
        if (init_res.IsError()) {
            LOG_ERROR(Core,
                      "Save state: InitializeRestoredUserThread failed for thread {:#x} ({:#x})",
                      rec.thread_id, init_res.raw);
            if (has_saved_running_thread) {
                process->DecrementRunningThreadCount(kernel);
            }
            return Result::LayoutMismatch;
        }

        thread_reservation.Commit();
        Kernel::KThread::Register(kernel, raw_thread);

        if (version >= 2 && rec.tls_address == 0) {
            LOG_ERROR(Core, "Save state: user thread {:#x} has zero TLS address", rec.thread_id);
            if (has_saved_running_thread) {
                process->DecrementRunningThreadCount(kernel);
            }
            return Result::Corrupt;
        }
        if (rec.tls_address != 0) {
            process->GetMemory().WriteBlock(rec.tls_address, rec.tls_bytes.data(),
                                            rec.tls_bytes.size());
        }

        Kernel::Svc::ThreadContext cpu_ctx{};
        if (!CpuState::TakeSavedThreadContext(rec.thread_id, cpu_ctx)) {
            LOG_ERROR(Core, "Save state: missing CPU context in CPUS for recreated thread {:#x}",
                      rec.thread_id);
            if (has_saved_running_thread) {
                process->DecrementRunningThreadCount(kernel);
            }
            return Result::LayoutMismatch;
        }
        raw_thread->GetContext() = cpu_ctx;
        if (NeedsPendingSvcReturn(rec)) {
            ApplyPendingSvcReturn(rec, raw_thread->GetContext());
        }

        if (!is_terminated) {
            if (rec.virtual_affinity_mask == 0) {
                LOG_ERROR(Core,
                          "Save state: zero virtual affinity mask on recreated thread {:#x}",
                          rec.thread_id);
                if (has_saved_running_thread) {
                    process->DecrementRunningThreadCount(kernel);
                }
                return Result::LayoutMismatch;
            }
            const ::Result mask_res = raw_thread->SetCoreMask(
                kernel, rec.virtual_ideal_core_id, rec.virtual_affinity_mask);
            if (mask_res.IsError()) {
                LOG_ERROR(Core,
                          "Save state: SetCoreMask failed on recreated thread {:#x} ({:#x})",
                          rec.thread_id, mask_res.raw);
                if (has_saved_running_thread) {
                    process->DecrementRunningThreadCount(kernel);
                }
                return Result::LayoutMismatch;
            }

            if (keep_system_suspended) {
                raw_thread->RequestSuspend(kernel, Kernel::SuspendType::System);
            }

            {
                Kernel::KScopedSchedulerLock sched_lk{kernel};
                if (saved_state == Kernel::ThreadState::Waiting) {
                    PatchContextForSvcReexecution(is_64bit, rec, snapshot.saved_global_tick,
                                                  raw_thread->GetContext());
                    raw_thread->SetCvWaitRestorePending(static_cast<WaitKind>(rec.wait_kind) ==
                                                          WaitKind::WaitProcessWideKeyAtomic);
                    if (static_cast<WaitKind>(rec.wait_kind) == WaitKind::WaitProcessWideKeyAtomic) {
                        process->GetConditionVariableForSaveState().AddSaveStateRestoreWaiter(
                        is_64bit ? rec.svc_args[1] : static_cast<u32>(rec.svc_args[1]),
                        rec.thread_id, rec.priority);
                    }
                }
                ApplyGuestSuspendMask(kernel, raw_thread, rec.suspend_request_mask);
            }

            if (IsRunningLifecycleState(saved_state)) {
                threads_to_start.push_back(raw_thread);
            }
        } else {
            raw_thread->MarkRestoredTerminated(kernel, rec.priority, rec.base_priority);
        }

        recreated_by_id.emplace(rec.thread_id, raw_thread);
        recreated_refs.push_back(std::move(thread_ref));
    }

    LOG_INFO(Core, "Save state: KRNL apply step 4 (thread handles)");
    for (const auto* entry : handles_to_register) {
        Kernel::KThread* target = nullptr;
        if (const auto it = recreated_by_id.find(entry->thread_id); it != recreated_by_id.end()) {
            target = it->second;
        } else if (const auto found_surviving = surviving_by_id.find(entry->thread_id);
                   found_surviving != surviving_by_id.end()) {
            target = found_surviving->second;
        }
        if (target == nullptr) {
            LOG_ERROR(Core, "Save state: cannot find KThread {:#x} for handle {:#x}",
                      entry->thread_id, entry->handle);
            if (has_saved_running_thread) {
                process->DecrementRunningThreadCount(kernel);
            }
            return Result::LayoutMismatch;
        }
        const ::Result reg_res =
            process->GetHandleTable().RegisterAt(kernel, entry->handle, target);
        if (reg_res.IsError()) {
            LOG_ERROR(Core, "Save state: RegisterAt failed for handle {:#x} ({:#x})",
                      entry->handle, reg_res.raw);
            if (has_saved_running_thread) {
                process->DecrementRunningThreadCount(kernel);
            }
            return Result::LayoutMismatch;
        }
    }

    LOG_INFO(Core, "Save state: KRNL apply step 5 (start threads)");
    for (Kernel::KThread* thread : threads_to_start) {
        thread->SetEnteredKernel();
        const ::Result run_res = thread->Run(kernel);
        if (run_res.IsError()) {
            LOG_ERROR(Core, "Save state: Run() failed on restored thread {:#x} ({:#x})",
                      thread->GetThreadId(), run_res.raw);
            if (has_saved_running_thread) {
                process->DecrementRunningThreadCount(kernel);
            }
            return Result::LayoutMismatch;
        }
    }

    if (has_saved_running_thread) {
        process->DecrementRunningThreadCount(kernel);
    }

    LOG_INFO(Core,
             "Save state: reconciled kernel state (fresh_boot={}, surviving={}, recreated={}, "
             "removed={}, closed_handles={}, restored_handles={})",
             ctx.fresh_boot, surviving.size(), recreated_refs.size(), removed_count,
             handles_to_close.size(), handles_to_register.size());
    return Result::Success;
}

}
