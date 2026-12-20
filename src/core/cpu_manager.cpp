// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <chrono>
#include <string>

#include <fmt/format.h>

#include "common/fiber.h"
#include "common/scope_exit.h"
#include "common/thread.h"
#include "common/settings.h"
#include "core/core.h"
#include "core/core_timing.h"
#include "core/cpu_manager.h"
#include "core/debugger/det_log.h"
#include "core/det_mode.h"
#include "core/hle/kernel/k_interrupt_manager.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/kernel/k_scheduler.h"
#include "core/hle/kernel/k_thread.h"
#include "core/hle/kernel/k_worker_task_manager.h"
#include "core/hle/kernel/kernel.h"
#include "core/hle/kernel/physical_core.h"
#include "video_core/gpu.h"

namespace Core {

CpuManager::CpuManager(System& system_) : system{system_} {}
CpuManager::~CpuManager() = default;

void CpuManager::Initialize() {
    num_cores = is_multicore ? Core::Hardware::NUM_CPU_CORES : 1;
    Core::Det::ActivateMode(is_multicore);
    det_resume_core = Core::Hardware::NUM_CPU_CORES;
    det_resume_idle_count = 0;
    det_hold_steps = 0;
    det_progress = 0;
    det_claim_progress = ~u64{};
    det_claim_wakes = 0;
    det_stuck_ns = -1;
    det_stuck_since = {};
    det_stuck_reported = {};
    det_stuck_progress = 0;
    det_progress_since = {};
    det_last_path = "none";
    gpu_barrier.emplace(num_cores + 1);
    for (std::size_t core = 0; core < num_cores; core++)
        core_data[core].host_thread = std::jthread([this, core](std::stop_token token) {
            RunThread(token, core);
        });
}

void CpuManager::Shutdown() {
    for (std::size_t core = 0; core < num_cores; core++) {
        if (core_data[core].host_thread.joinable()) {
            core_data[core].host_thread.request_stop();
            core_data[core].host_thread.join();
        }
    }
}

void CpuManager::GuestThreadFunction(Kernel::KernelCore& kernel) {
    if (is_multicore) {
        MultiCoreRunGuestThread(kernel);
    } else {
        SingleCoreRunGuestThread(kernel);
    }
}

void CpuManager::IdleThreadFunction(Kernel::KernelCore& kernel) {
    if (is_multicore) {
        MultiCoreRunIdleThread(kernel);
    } else {
        SingleCoreRunIdleThread(kernel);
    }
}

void CpuManager::ShutdownThreadFunction(Kernel::KernelCore& kernel) {
    ShutdownThread(kernel);
}

void CpuManager::HandleInterrupt(Kernel::KernelCore& kernel) {
    auto core_index = kernel.CurrentPhysicalCoreIndex();
    Kernel::KInterruptManager::HandleInterrupt(kernel, s32(core_index));
}


void CpuManager::MultiCoreRunGuestThread(Kernel::KernelCore& kernel) {
    auto* thread = Kernel::GetCurrentThreadPointer(kernel);
    kernel.CurrentScheduler()->OnThreadStart(kernel);

    while (true) {
        auto* physical_core = &kernel.CurrentPhysicalCore();
        while (!physical_core->IsInterrupted()) {
            physical_core->RunThread(kernel, thread);
            physical_core = &kernel.CurrentPhysicalCore();
        }
        HandleInterrupt(kernel);
    }
}

void CpuManager::MultiCoreRunIdleThread(Kernel::KernelCore& kernel) {
    kernel.CurrentScheduler()->OnThreadStart(kernel);
    while (true) {
        auto& physical_core = kernel.CurrentPhysicalCore();
        if (!physical_core.IsInterrupted()) {
            physical_core.Idle(kernel);
        }
        HandleInterrupt(kernel);
    }
}


void CpuManager::SingleCoreRunGuestThread(Kernel::KernelCore& kernel) {
    auto* thread = Kernel::GetCurrentThreadPointer(kernel);
    kernel.CurrentScheduler()->OnThreadStart(kernel);

    while (true) {
        auto* physical_core = &kernel.CurrentPhysicalCore();
        if (!physical_core->IsInterrupted()) {
            if (!Core::Det::RepliesHeld()) {
                physical_core->RunThread(kernel, thread);
                physical_core = &kernel.CurrentPhysicalCore();
            } else if (det_resume_core == Core::Hardware::NUM_CPU_CORES) {
                det_resume_core = current_core.load();
                det_resume_idle_count = idle_count;
            }
        }

        if (!Core::Det::RepliesHeld()) {
            kernel.SetIsPhantomModeForSingleCore(true);
            system.CoreTiming().Advance();
            kernel.SetIsPhantomModeForSingleCore(false);
        }

        PreemptSingleCore(kernel);
        HandleInterrupt(kernel);
    }
}

void CpuManager::SingleCoreRunIdleThread(Kernel::KernelCore& kernel) {
    kernel.CurrentScheduler()->OnThreadStart(kernel);
    const bool deterministic = Core::Det::ModeActive();
    while (true) {
        PreemptSingleCore(kernel, false);
        if (!deterministic) {
            system.CoreTiming().AddTicks(1000U);
        }
        idle_count++;
        HandleInterrupt(kernel);
    }
}

void CpuManager::ReportDeterministicStall(Kernel::KernelCore& kernel) {
    const s64 now_ns = system.CoreTiming().GetGlobalTimeNs().count();
    const auto wall = std::chrono::steady_clock::now();
    if (det_progress != det_stuck_progress ||
        det_progress_since == std::chrono::steady_clock::time_point{}) {
        det_stuck_progress = det_progress;
        det_progress_since = wall;
    }
    if (now_ns != det_stuck_ns) {
        det_stuck_ns = now_ns;
        det_stuck_since = wall;
    }
    const bool time_stuck = wall - det_stuck_since >= std::chrono::seconds{1};
    const bool threads_stuck = wall - det_progress_since >= std::chrono::seconds{2};
    if ((!time_stuck && !threads_stuck) ||
        (det_stuck_reported != std::chrono::steady_clock::time_point{} &&
         wall - det_stuck_reported < std::chrono::seconds{10})) {
        return;
    }
    det_stuck_reported = wall;
    std::string cores;
    for (std::size_t core = 0; core < Core::Hardware::NUM_CPU_CORES; ++core) {
        auto& scheduler = kernel.Scheduler(core);
        cores += fmt::format(" {}:{}{}", core, scheduler.IsIdle() ? "idle" : "busy",
                             scheduler.HasWork() ? "+work" : "");
    }
    std::string threads;
    if (auto* process = system.ApplicationProcess()) {
        u32 count = 0;
        for (const auto& thread : process->GetThreadList()) {
            if (count++ == 64) {
                threads += " ...";
                break;
            }
            threads += fmt::format(" {}:s{}w{}", thread.GetThreadId(),
                                   static_cast<u32>(thread.GetState()),
                                   static_cast<u32>(thread.GetWaitReasonForDebugging()));
        }
    }
    const auto next = system.CoreTiming().NextEventTime();
    LOG_ERROR(Core,
              "Deterministic mode: no progress ({}): guest time {} ns, unchanged for {} ms; "
              "last idle path {}, next event {}, held={}, unresolved={}, claim={}/{}; cores{}; "
              "requests: {}; app threads (id:state,wait reason){}",
              time_stuck ? "guest time frozen" : "no guest thread ran for 2 s", now_ns,
              std::chrono::duration_cast<std::chrono::milliseconds>(wall - det_stuck_since).count(),
              det_last_path, next ? fmt::format("{}", *next) : std::string{"none"},
              Core::Det::RepliesHeld() ? 1 : 0, Core::Det::HostRequestsUnresolved() ? 1 : 0,
              det_claim_progress == ~u64{} ? std::string{"none"} : fmt::format("{}", det_claim_progress),
              det_progress, cores, Core::Det::DescribeHostRequests(system), threads);
}

void CpuManager::DeterministicIdle(Kernel::KernelCore& kernel) {
    if (Core::Det::RepliesHeld()) {
        det_last_path = "held";
        return;
    }

    const u64 host_wakes = Core::Det::HostWakeCount();

    bool busy = false;
    for (std::size_t core = 0; core < Core::Hardware::NUM_CPU_CORES; ++core) {
        busy = busy || kernel.Scheduler(core).HasWork();
    }
    if (busy && (det_claim_progress != det_progress || det_claim_wakes != host_wakes)) {
        det_claim_progress = det_progress;
        det_claim_wakes = host_wakes;
        det_last_path = "claim";
        return;
    }
    det_claim_progress = ~u64{};

    if (!Core::Det::HostRequestsUnresolved() && Core::Det::GpuWindow(system, "idle")) {
        for (std::size_t core = 0; core < Core::Hardware::NUM_CPU_CORES; ++core) {
            if (kernel.Scheduler(core).HasWork()) {
                det_last_path = "gpu-woke";
                return;
            }
        }
    }

    det_last_path = "skip";
    if (Core::Det::Enabled()) {
        if (const auto next = system.CoreTiming().NextEventTime();
            next && *next > system.CoreTiming().GetGlobalTimeNs().count()) {
            Core::Det::OnSkip(system, system.CoreTiming().NextEventName(), *next);
        }
    }
    if (!system.CoreTiming().SkipToNextEvent()) {
        system.CoreTiming().AddTicks(1000U);
    }
}

void CpuManager::PreemptSingleCore(Kernel::KernelCore& kernel, bool from_running_environment) {
    const bool deterministic = Core::Det::ModeActive();
    if (deterministic) {
        Core::Det::CpuHeartbeat();
        ReportDeterministicStall(kernel);
        kernel.SetIsPhantomModeForSingleCore(true);
        kernel.WorkerTaskManager().RunDeterministicTasks(kernel);
        kernel.SetIsPhantomModeForSingleCore(false);
        if (Core::Det::RepliesHeld()) {
            if (det_hold_steps >= Core::Hardware::NUM_CPU_CORES) {
                Core::Det::ServiceHeldReplies(system);
                kernel.SetIsPhantomModeForSingleCore(true);
                Core::Det::ApplyHostReplies(system);
                kernel.SetIsPhantomModeForSingleCore(false);
            }
            ++det_hold_steps;
        }
        if (!Core::Det::RepliesHeld()) {
            det_hold_steps = 0;
        }
        if (det_resume_core != Core::Hardware::NUM_CPU_CORES && !Core::Det::RepliesHeld()) {
            current_core.store((det_resume_core + Core::Hardware::NUM_CPU_CORES - 1) %
                               Core::Hardware::NUM_CPU_CORES);
            idle_count = det_resume_idle_count;
            det_resume_core = Core::Hardware::NUM_CPU_CORES;
        }
    }
    const std::size_t idle_passes = deterministic ? Core::Hardware::NUM_CPU_CORES : 4;
    if (idle_count >= idle_passes || from_running_environment) {
        if (!from_running_environment) {
            if (deterministic) {
                DeterministicIdle(kernel);
            } else {
                system.CoreTiming().Idle();
            }
            idle_count = 0;
        }
        if (!deterministic || !Core::Det::RepliesHeld()) {
            kernel.SetIsPhantomModeForSingleCore(true);
            system.CoreTiming().Advance();
            if (deterministic) {
                Core::Det::RunDeferred();
            }
            kernel.SetIsPhantomModeForSingleCore(false);
        }
    }
    current_core.store((current_core + 1) % Core::Hardware::NUM_CPU_CORES);
    system.CoreTiming().ResetTicks();
    kernel.Scheduler(current_core).PreemptSingleCore(kernel);

    if (!kernel.Scheduler(current_core).IsIdle()) {
        idle_count = 0;
        ++det_progress;
    }
}

void CpuManager::GuestActivate(Kernel::KernelCore& kernel) {
    auto* scheduler = kernel.CurrentScheduler();
    scheduler->Activate(kernel);
    UNREACHABLE();
}

void CpuManager::ShutdownThread(Kernel::KernelCore& kernel) {
    auto* thread = kernel.GetCurrentEmuThread();
    auto core = is_multicore ? kernel.CurrentPhysicalCoreIndex() : 0;
    Common::Fiber::YieldTo(thread->GetHostContext(), *core_data[core].host_context);
    UNREACHABLE();
}

void CpuManager::RunThread(std::stop_token token, std::size_t core) {
    system.RegisterCoreThread(core);
    std::string name = is_multicore ? ("CPUCore_" + std::to_string(core)) : std::string{"CPUThread"};
    Common::SetCurrentThreadName(name.c_str());
    Common::SetCurrentThreadPriority(Common::ThreadPriority::Critical);
    Common::SetCurrentThreadToPerformanceCores();
    auto& data = core_data[core];
    data.host_context = Common::Fiber::ThreadToFiber();

    SCOPE_EXIT {
        data.host_context->Exit();
    };

    if (!gpu_barrier->Sync(token)) {
        return;
    }

    if (!is_async_gpu && !is_multicore) {
        system.GPU().ObtainContext();
    }

    if (!is_multicore) {
        Core::Det::MarkCpuThread(system);
    }

    auto& kernel = system.Kernel();
    auto& scheduler = *kernel.CurrentScheduler();
    auto* thread = scheduler.GetSchedulerCurrentThread();
    Kernel::SetCurrentThread(kernel, thread);

    Common::Fiber::YieldTo(data.host_context, *thread->GetHostContext());
}

}
