// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <cstddef>
#include <mutex>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "common/logging.h"
#include "core/arm/arm_interface.h"
#include "core/arm/exclusive_monitor.h"
#include "core/core.h"
#include "core/hardware_properties.h"
#include "core/hle/kernel/k_light_lock.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/kernel/k_scheduler.h"
#include "core/hle/kernel/k_thread.h"
#include "core/hle/kernel/kernel.h"
#include "core/hle/kernel/physical_core.h"
#include "core/savestate/cpu_state.h"

namespace Core::SaveState::CpuState {

namespace {

using Common::SaveState::Archive;

struct SavedThreadRecord {
    u64 thread_id = 0;
    u64 tls_address = 0;
    Kernel::Svc::ThreadContext context{};
};
static_assert(std::is_trivially_copyable_v<Kernel::Svc::ThreadContext>);

constexpr size_t SerializedRecordSize =
    sizeof(u64) + sizeof(u64) + sizeof(Kernel::Svc::ThreadContext);

Kernel::Svc::ThreadContext ReadThreadContext(Core::System& system, Kernel::KProcess& process,
                                             const Kernel::KThread& thread) {
    Kernel::Svc::ThreadContext ctx = thread.GetContext();
    auto& kernel = system.Kernel();
    for (std::size_t core = 0; core < Core::Hardware::NUM_CPU_CORES; ++core) {
        if (kernel.Scheduler(core).GetSchedulerCurrentThread() == &thread) {
            if (auto* arm = process.GetArmInterface(core); arm != nullptr) {
                arm->GetContext(ctx);
            }
            break;
        }
    }
    return ctx;
}

std::mutex g_handoff_mutex;
std::unordered_set<u64> g_validated_thread_ids;
std::unordered_map<u64, Kernel::Svc::ThreadContext> g_saved_contexts;

bool ValidateUniqueThreadIds(const std::vector<SavedThreadRecord>& saved) {
    std::unordered_set<u64> seen;
    seen.reserve(saved.size());
    for (const auto& entry : saved) {
        if (!seen.emplace(entry.thread_id).second) {
            LOG_ERROR(Core, "Save state: duplicate thread id {:#x} in CPU state", entry.thread_id);
            return false;
        }
    }
    return true;
}

} // namespace

Result Save(Core::System& system, Archive& ar) {
    auto* process = system.ApplicationProcess();
    if (process == nullptr) {
        return Result::NoApplication;
    }

    u64 program_id = process->GetProgramId();
    u8 is_64bit = process->Is64Bit() ? 1 : 0;

    std::vector<SavedThreadRecord> records;
    {
        Kernel::KScopedLightLock lk{process->GetListLock()};
        for (const auto& thread : process->GetThreadList()) {
            records.push_back(SavedThreadRecord{
                .thread_id = thread.GetThreadId(),
                .tls_address = GetInteger(thread.GetTlsAddress()),
                .context = ReadThreadContext(system, *process, thread),
            });
        }
    }

    std::sort(records.begin(), records.end(),
              [](const SavedThreadRecord& lhs, const SavedThreadRecord& rhs) {
                  return lhs.thread_id < rhs.thread_id;
              });

    ar.Do(program_id);
    ar.Do(is_64bit);
    u64 count = records.size();
    ar.Do(count);
    for (auto& rec : records) {
        ar.Do(rec.thread_id);
        ar.Do(rec.tls_address);
        ar.Do(rec.context);
    }

    if (!ar.Ok()) {
        return Result::Corrupt;
    }
    LOG_INFO(Core, "Save state: {} CPU thread contexts", records.size());
    return Result::Success;
}

Result Load(Core::System& system, Archive& ar, u32 version, const LoadContext& ctx) {
    (void)version;

    auto* process = system.ApplicationProcess();
    if (process == nullptr) {
        return Result::NoApplication;
    }

    u64 program_id = 0;
    u8 is_64bit = 0;
    u64 count = 0;
    ar.Do(program_id);
    ar.Do(is_64bit);
    ar.Do(count);
    if (!ar.Ok()) {
        return Result::Corrupt;
    }
    if (program_id != process->GetProgramId()) {
        return Result::ProgramMismatch;
    }
    if (is_64bit != (process->Is64Bit() ? 1 : 0)) {
        LOG_ERROR(Core, "Save state: process bitness mismatch");
        return Result::LayoutMismatch;
    }
    if (count > ar.Remaining() / SerializedRecordSize) {
        ar.Fail("CPU thread count exceeds the remaining data");
        return Result::Corrupt;
    }

    std::vector<SavedThreadRecord> records(static_cast<size_t>(count));
    for (auto& rec : records) {
        ar.Do(rec.thread_id);
        ar.Do(rec.tls_address);
        ar.Do(rec.context);
    }
    if (!ar.Ok()) {
        return Result::Corrupt;
    }

    if (!ValidateUniqueThreadIds(records)) {
        return Result::LayoutMismatch;
    }

    if (ctx.phase == LoadPhase::Validate) {
        std::scoped_lock lock{g_handoff_mutex};
        g_validated_thread_ids.clear();
        g_validated_thread_ids.reserve(records.size());
        for (const auto& rec : records) {
            g_validated_thread_ids.insert(rec.thread_id);
        }
        return Result::Success;
    }

    std::unordered_map<u64, Kernel::KThread*> current_by_id;
    {
        Kernel::KScopedLightLock lk{process->GetListLock()};
        for (auto& thread : process->GetThreadList()) {
            current_by_id.emplace(thread.GetThreadId(), &thread);
        }
    }

    {
        std::scoped_lock lock{g_handoff_mutex};
        g_saved_contexts.clear();
        g_saved_contexts.reserve(records.size());
        for (const auto& rec : records) {
            g_saved_contexts.emplace(rec.thread_id, rec.context);
        }
    }

    auto& kernel = system.Kernel();
    std::size_t restored_existing = 0;
    for (const auto& rec : records) {
        const auto it = current_by_id.find(rec.thread_id);
        if (it == current_by_id.end()) {
            continue;
        }
        Kernel::KThread* thread = it->second;
        const u64 current_tls = GetInteger(thread->GetTlsAddress());
        if (rec.tls_address != current_tls) {
            LOG_WARNING(Core,
                        "Save state: thread {:#x} TLS address differs ({:#x} vs {:#x})",
                        rec.thread_id, rec.tls_address, current_tls);
        }

        thread->GetContext() = rec.context;
        ++restored_existing;

        // Under System::Pause every guest thread is already unloaded from PhysicalCore; if a
        // thread happens to remain active on a core, push the restored context into its JIT.
        for (std::size_t core = 0; core < Core::Hardware::NUM_CPU_CORES; ++core) {
            if (kernel.Scheduler(core).GetSchedulerCurrentThread() == thread) {
                kernel.PhysicalCore(core).LoadContext(thread);
                break;
            }
        }
    }

    // Drop all compiled code blocks and reset exclusive monitors so guest code recompiles
    // against restored memory and registers.
    for (std::size_t core = 0; core < Core::Hardware::NUM_CPU_CORES; ++core) {
        if (auto* arm = process->GetArmInterface(core); arm != nullptr) {
            arm->ClearInstructionCache();
            process->GetExclusiveMonitor().ClearExclusive(core);
        }
    }

    LOG_INFO(Core,
             "Save state: restored {} existing CPU thread contexts ({} stashed for KRNL) and "
             "cleared JIT caches",
             restored_existing, records.size() - restored_existing);
    return Result::Success;
}

bool HasValidatedThreads() {
    std::scoped_lock lock{g_handoff_mutex};
    return !g_validated_thread_ids.empty();
}

bool HasValidatedThread(u64 thread_id) {
    std::scoped_lock lock{g_handoff_mutex};
    return g_validated_thread_ids.contains(thread_id);
}

bool TakeSavedThreadContext(u64 thread_id, Kernel::Svc::ThreadContext& out_context) {
    std::scoped_lock lock{g_handoff_mutex};
    const auto it = g_saved_contexts.find(thread_id);
    if (it == g_saved_contexts.end()) {
        return false;
    }
    out_context = it->second;
    g_saved_contexts.erase(it);
    return true;
}

void ClearSavedThreadContexts() {
    std::scoped_lock lock{g_handoff_mutex};
    g_saved_contexts.clear();
    g_validated_thread_ids.clear();
}

} // namespace Core::SaveState::CpuState
