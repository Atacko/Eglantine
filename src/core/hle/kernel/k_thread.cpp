// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <vector>
#include <array>

#include "common/assert.h"
#include "common/bit_util.h"
#include "common/common_funcs.h"
#include "common/common_types.h"
#include "common/fiber.h"
#include "common/logging.h"
#include "common/settings.h"
#include "common/random.h"
#include "core/core.h"
#include "core/det_mode.h"
#include "core/cpu_manager.h"
#include "core/hardware_properties.h"
#include "core/hle/kernel/k_condition_variable.h"
#include "core/hle/kernel/k_handle_table.h"
#include "core/hle/kernel/k_memory_layout.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/kernel/k_resource_limit.h"
#include "core/hle/kernel/k_scheduler.h"
#include "core/hle/kernel/k_scoped_scheduler_lock_and_sleep.h"
#include "core/hle/kernel/k_system_control.h"
#include "core/hle/kernel/k_thread.h"
#include "core/hle/kernel/k_thread_queue.h"
#include "core/hle/kernel/k_worker_task_manager.h"
#include "core/hle/kernel/kernel.h"
#include "core/hle/kernel/svc.h"
#include "core/hle/kernel/svc_results.h"
#include "core/hle/kernel/svc_types.h"
#include "core/hle/result.h"
#include "core/memory.h"

namespace {

constexpr inline s32 TerminatingThreadPriority = Kernel::Svc::SystemThreadPriorityHighest - 1;

static void ResetThreadContext32(Kernel::Svc::ThreadContext& ctx, u64 stack_top, u64 entry_point, u64 arg) {
    ctx = {};
    ctx.r[0] = arg;
    ctx.r[15] = entry_point;
    ctx.r[13] = stack_top;
    ctx.fpcr = 0;
    ctx.fpsr = 0;
}

static void ResetThreadContext64(Kernel::Svc::ThreadContext& ctx, u64 stack_top, u64 entry_point, u64 arg) {
    ctx = {};
    ctx.r[0] = arg;
    if (Core::Det::g_mode_requested) {
        u64 z = Core::Det::NextThreadSeed() * 0x9e3779b97f4a7c15ULL;
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        ctx.r[18] = (z ^ (z >> 31)) | 1;
    } else {
        ctx.r[18] = Common::Random::Random64(0) | 1;
    }
    ctx.pc = entry_point;
    ctx.sp = stack_top;
    ctx.fpcr = 0;
    ctx.fpsr = 0;
}
}

namespace Kernel {
    namespace {

        struct ThreadLocalRegion {
            static constexpr std::size_t MessageBufferSize = 0x100;
            std::array<u32, MessageBufferSize / sizeof(u32)> message_buffer;
            std::atomic_uint16_t disable_count;
            std::atomic_uint16_t interrupt_flag;
            std::atomic_uint8_t cache_maintenance_flag;
            std::atomic_int64_t thread_cpu_time;
            std::atomic_uint32_t current_thread_handle;
        };
        static_assert(offsetof(ThreadLocalRegion, disable_count) == 0x100);
        static_assert(offsetof(ThreadLocalRegion, interrupt_flag) == 0x102);
        static_assert(offsetof(ThreadLocalRegion, cache_maintenance_flag) == 0x104);
        static_assert(offsetof(ThreadLocalRegion, thread_cpu_time) == 0x108);
        static_assert(offsetof(ThreadLocalRegion, current_thread_handle) == 0x110);

        class ThreadQueueImplForKThreadSleep final : public KThreadQueueWithoutEndWait {
        public:
            explicit ThreadQueueImplForKThreadSleep(KernelCore& kernel)
                : KThreadQueueWithoutEndWait(kernel) {}
        };

        class ThreadQueueImplForKThreadSetProperty final : public KThreadQueue {
        public:
            explicit ThreadQueueImplForKThreadSetProperty(KernelCore& kernel, KThread::WaiterList* wl)
                : KThreadQueue(kernel), m_wait_list(wl) {}

            void CancelWait(KernelCore& kernel, KThread* waiting_thread, Result wait_result, bool cancel_timer_task) override {
                m_wait_list->erase(m_wait_list->iterator_to(*waiting_thread));

                KThreadQueue::CancelWait(kernel, waiting_thread, wait_result, cancel_timer_task);
            }

        private:
            KThread::WaiterList* m_wait_list{};
        };

    }

    KThread::KThread(KernelCore& kernel)
        : KAutoObjectWithSlabHeapAndContainer{kernel}, m_activity_pause_lock{kernel} {}
    KThread::~KThread() = default;

    Result KThread::Initialize(KernelCore& kernel, KThreadFunction func, uintptr_t arg, KProcessAddress user_stack_top,
                               s32 prio, s32 virt_core, KProcess* owner, ThreadType type,
                               RestoreOptions restore) {
        ASSERT((type == ThreadType::Main) || (type == ThreadType::Dummy) ||
               (Svc::HighestThreadPriority <= prio && prio <= Svc::LowestThreadPriority));
        ASSERT((owner != nullptr) || (type != ThreadType::User));
        ASSERT(0 <= virt_core && virt_core < static_cast<s32>(Common::BitSize<u64>()));

        const s32 phys_core = Core::Hardware::VirtualToPhysicalCoreMap[virt_core];
        ASSERT(0 <= phys_core && phys_core < static_cast<s32>(Core::Hardware::NUM_CPU_CORES));

        m_tls_address = {};

        switch (type) {
        case ThreadType::Main:
            ASSERT(arg == 0);
            [[fallthrough]];
        case ThreadType::User:
            ASSERT(((owner == nullptr) ||
                    (owner->GetCoreMask() | (1ULL << virt_core)) == owner->GetCoreMask()));
            ASSERT(((owner == nullptr) || (prio > Svc::LowestThreadPriority) ||
                    (owner->GetPriorityMask() | (1ULL << prio)) == owner->GetPriorityMask()));
            break;
        case ThreadType::HighPriority:
        case ThreadType::Dummy:
            break;
        case ThreadType::Kernel:
            UNIMPLEMENTED();
            break;
        default:
            ASSERT_MSG(false, "KThread::Initialize: Unknown ThreadType {}", static_cast<u32>(type));
            break;
        }
        m_thread_type = type;

        m_virtual_ideal_core_id = virt_core;
        m_physical_ideal_core_id = phys_core;
        m_virtual_affinity_mask = 1ULL << virt_core;
        m_physical_affinity_mask.SetAffinity(phys_core, true);

        m_thread_state = (type == ThreadType::Main || type == ThreadType::Dummy)
                             ? ThreadState::Runnable
                             : ThreadState::Initialized;

        m_tls_address = 0;

        m_parent = nullptr;
        m_condvar_tree = nullptr;

        m_signaled = false;
        m_termination_requested = false;
        m_wait_cancelled = false;
        m_cancellable = false;

        m_core_id = phys_core;
        m_wait_result = ResultNoSynchronizationObject;

        m_priority = prio;
        m_base_priority = prio;

        m_wait_queue = nullptr;

        m_suspend_request_flags = 0;
        m_suspend_allowed_flags = static_cast<u32>(ThreadState::SuspendFlagMask);

        m_debug_attached = false;
        m_priority_inheritance_count = 0;

        m_schedule_count = -1;
        m_last_scheduled_tick = 0;
        m_light_ipc_data = nullptr;

        m_waiting_lock_info = nullptr;
        m_num_core_migration_disables = 0;

        m_num_kernel_waiters = 0;

        m_current_core_id = phys_core;

        m_resource_limit_release_hint = false;
        m_cpu_time = 0;

        m_stack_top = user_stack_top;
        m_argument = arg;

        std::memset(static_cast<void*>(std::addressof(this->GetStackParameters())), 0,
                    sizeof(StackParameters));

        if (owner != nullptr) {
            if (type == ThreadType::User) {
                if (restore.use_restore) {
                    if (restore.tls_address != 0) {
                        R_TRY(owner->CreateThreadLocalRegionAt(kernel, restore.tls_address));
                        m_tls_address = restore.tls_address;
                    }
                } else {
                    R_TRY(owner->CreateThreadLocalRegion(kernel, std::addressof(m_tls_address)));
                    owner->GetMemory().ZeroBlock(m_tls_address, Svc::ThreadLocalRegionSize);
                }
            }

            m_parent = owner;
            m_parent->Open(kernel);
        }

        if (m_parent != nullptr && !m_parent->Is64Bit()) {
            ResetThreadContext32(m_thread_context, GetInteger(user_stack_top), GetInteger(func), arg);
        } else {
            ResetThreadContext64(m_thread_context, GetInteger(user_stack_top), GetInteger(func), arg);
        }

        StackParameters& sp = this->GetStackParameters();
        sp.cur_thread = this;
        sp.disable_count = 1;
        this->SetInExceptionHandler();

        if (restore.use_restore) {
            m_thread_id = restore.thread_id;
            kernel.AdvanceThreadIDPast(restore.thread_id);
        } else {
            m_thread_id = kernel.CreateNewThreadID();
        }

        m_initialized = true;

        if (m_parent != nullptr) {
            m_parent->RegisterThread(kernel, this);
            if (m_parent->IsSuspended()) {
                RequestSuspend(kernel, SuspendType::Process);
            }
        }

        R_SUCCEED();
    }

    Result KThread::InitializeThread(KernelCore& kernel, KThread* thread, KThreadFunction func, uintptr_t arg,
                                     KProcessAddress user_stack_top, s32 prio, s32 core,
                                     KProcess* owner, ThreadType type,
                                     std::function<void()>&& init_func,
                                     RestoreOptions restore) {
        R_TRY(thread->Initialize(kernel, func, arg, user_stack_top, prio, core, owner, type,
                                 restore));

        thread->m_host_context = std::make_shared<Common::Fiber>(std::move(init_func));

        R_SUCCEED();
    }

    Result KThread::InitializeDummyThread(Core::System& system, KThread* thread, KProcess* owner) {
        R_TRY(thread->Initialize(system.Kernel(), {}, {}, {}, DummyThreadPriority, 3, owner, ThreadType::Dummy));

        thread->m_stack_parameters.disable_count = 0;

        R_SUCCEED();
    }

    Result KThread::InitializeMainThread(Core::System& system, KThread* thread, s32 virt_core) {
        R_RETURN(InitializeThread(system.Kernel(), thread, {}, {}, {}, IdleThreadPriority, virt_core, {}, ThreadType::Main, system.GetCpuManager().GetGuestActivateFunc(system.Kernel())));
    }

    Result KThread::InitializeIdleThread(Core::System& system, KThread* thread, s32 virt_core) {
        R_RETURN(InitializeThread(system.Kernel(), thread, {}, {}, {}, IdleThreadPriority, virt_core, {}, ThreadType::Main, system.GetCpuManager().GetIdleThreadStartFunc(system.Kernel())));
    }

    Result KThread::InitializeHighPriorityThread(Core::System& system, KThread* thread, KThreadFunction func, uintptr_t arg, s32 virt_core) {
        R_RETURN(InitializeThread(system.Kernel(), thread, func, arg, {}, {}, virt_core, nullptr, ThreadType::HighPriority, system.GetCpuManager().GetShutdownThreadStartFunc(system.Kernel())));
    }

    Result KThread::InitializeUserThread(Core::System& system, KThread* thread, KThreadFunction func, uintptr_t arg, KProcessAddress user_stack_top, s32 prio, s32 virt_core, KProcess* owner) {
        system.Kernel().GlobalSchedulerContext().AddThread(thread);
        R_RETURN(InitializeThread(system.Kernel(), thread, func, arg, user_stack_top, prio, virt_core, owner, ThreadType::User, system.GetCpuManager().GetGuestThreadFunc(system.Kernel())));
    }

    Result KThread::InitializeRestoredUserThread(Core::System& system, KThread* thread,
                                                 uintptr_t arg, KProcessAddress user_stack_top,
                                                 s32 prio, s32 virt_core, KProcess* owner,
                                                 u64 thread_id, KProcessAddress tls_address,
                                                 bool is_terminated) {
        auto& kernel = system.Kernel();
        const RestoreOptions restore{
            .thread_id = thread_id,
            .tls_address = tls_address,
            .use_restore = true,
        };
        if (is_terminated) {
            R_RETURN(thread->Initialize(kernel, {}, arg, user_stack_top, prio, virt_core, owner,
                                        ThreadType::User, restore));
        }

        kernel.GlobalSchedulerContext().AddThread(thread);
        const Result res = InitializeThread(
            kernel, thread, {}, arg, user_stack_top, prio, virt_core, owner, ThreadType::User,
            system.GetCpuManager().GetGuestThreadFunc(kernel), restore);
        if (res.IsError()) {
            kernel.GlobalSchedulerContext().RemoveThreadIfPresent(thread);
        }
        R_RETURN(res);
    }

    Result KThread::InitializeServiceThread(Core::System& system, KThread* thread, std::function<void()>&& func, s32 prio, s32 virt_core, KProcess* owner) {
        system.Kernel().GlobalSchedulerContext().AddThread(thread);
        std::function<void()> func2{[&system, func_{std::move(func)}] {
            system.Kernel().CurrentScheduler()->OnThreadStart(system.Kernel());

            func_();

            Svc::ExitThread(system);
        }};

        R_RETURN(InitializeThread(system.Kernel(), thread, {}, {}, {}, prio, virt_core, owner, ThreadType::HighPriority,
                                  std::move(func2)));
    }

    void KThread::PostDestroy(KernelCore& kernel, uintptr_t arg) {
        KProcess* owner = reinterpret_cast<KProcess*>(arg & ~1ULL);
        const bool resource_limit_release_hint = (arg & 1);
        const s64 hint_value = (resource_limit_release_hint ? 0 : 1);
        if (owner != nullptr) {
            owner->GetResourceLimit()->Release(kernel, LimitableResource::ThreadCountMax, 1, hint_value);
            owner->Close(kernel);
        }
    }

    void KThread::Finalize(KernelCore& kernel) {
        if (m_parent != nullptr) {
            m_parent->UnregisterThread(kernel, this);
        }

        if (m_tls_address != 0) {
            ASSERT(m_parent->DeleteThreadLocalRegion(kernel, m_tls_address).IsSuccess());
        }

        {
            ASSERT(m_waiting_lock_info == nullptr);
            KScopedSchedulerLock sl{kernel};

            ASSERT(m_num_kernel_waiters == 0);

            auto it = m_held_lock_info_list.begin();
            while (it != m_held_lock_info_list.end()) {
                auto* const lock_info = std::addressof(*it);

                ASSERT(!lock_info->GetIsKernelAddressKey());

                while (lock_info->GetWaiterCount() != 0) {
                    KThread* const waiter = lock_info->GetHighestPriorityWaiter();

                    if (lock_info->RemoveWaiter(waiter)) {
                        ASSERT(lock_info->GetWaiterCount() == 0);
                    }

                    waiter->CancelWait(kernel, ResultInvalidState, true);
                }

                it = m_held_lock_info_list.erase(it);

                LockWithPriorityInheritanceInfo::Free(kernel, lock_info);
            }
        }

        m_host_context.reset();

        KSynchronizationObject::Finalize(kernel);
    }

    bool KThread::IsSignaled(KernelCore& kernel) const {
        return m_signaled;
    }

    void KThread::OnTimer(KernelCore& kernel) {
        ASSERT(KScheduler::IsSchedulerLockedByCurrentThread(kernel));

        if (this->GetState() == ThreadState::Waiting) {
            m_wait_queue->CancelWait(kernel, this, ResultTimedOut, false);
        }
    }

    void KThread::StartTermination(KernelCore& kernel) {
        ASSERT(KScheduler::IsSchedulerLockedByCurrentThread(kernel));

        if (m_parent != nullptr) {
            m_parent->ReleaseUserException(kernel, this);
            if (m_parent->GetPinnedThread(GetCurrentCoreId(kernel)) == this) {
                m_parent->UnpinCurrentThread(kernel);
            }
        }

        this->SetState(kernel, ThreadState::Terminated);

        if (m_parent != nullptr) {
            m_parent->ClearRunningThread(this);
        }

        KScheduler::ClearPreviousThread(kernel, this);

        this->RegisterDpc(DpcFlag::Terminated);
    }

    void KThread::FinishTermination(KernelCore& kernel) {
        if (m_parent != nullptr) {
            for (std::size_t i = 0; i < std::size_t(Core::Hardware::NUM_CPU_CORES); ++i) {
                KThread* core_thread{};
                do {
                    core_thread = kernel.Scheduler(i).GetSchedulerCurrentThread();
                } while (core_thread == this);
            }
        }

        KScopedSchedulerLock sl{kernel};

        m_signaled = true;
        KSynchronizationObject::NotifyAvailable(kernel);

        this->Close(kernel);
    }

    void KThread::DoWorkerTaskImpl(KernelCore& kernel) {
        this->FinishTermination(kernel);
    }

    void KThread::Pin(KernelCore& kernel, s32 current_core) {
        ASSERT(KScheduler::IsSchedulerLockedByCurrentThread(kernel));

        GetStackParameters().is_pinned = true;

        ASSERT(m_num_core_migration_disables == 0);
        {
            ++m_num_core_migration_disables;

            m_original_physical_ideal_core_id = m_physical_ideal_core_id;
            m_original_physical_affinity_mask = m_physical_affinity_mask;

            const s32 active_core = this->GetActiveCore();

            this->SetActiveCore(current_core);
            m_physical_ideal_core_id = current_core;
            m_physical_affinity_mask.SetAffinityMask(1ULL << current_core);

            if (active_core != current_core ||
                m_physical_affinity_mask.GetAffinityMask() !=
                    m_original_physical_affinity_mask.GetAffinityMask()) {
                KScheduler::OnThreadAffinityMaskChanged(kernel, this,
                                                        m_original_physical_affinity_mask, active_core);
                    }
        }

        {
            m_suspend_allowed_flags &= ~(1 << (static_cast<u32>(SuspendType::Thread) +
                                               static_cast<u32>(ThreadState::SuspendShift)));

            this->UpdateState(kernel);
        }

        ASSERT(m_parent != nullptr);
    }

    void KThread::Unpin(KernelCore& kernel) {
        ASSERT(KScheduler::IsSchedulerLockedByCurrentThread(kernel));

        this->GetStackParameters().is_pinned = false;

        ASSERT(m_num_core_migration_disables == 1);
        {
            m_num_core_migration_disables--;

            const KAffinityMask old_mask = m_physical_affinity_mask;

            m_physical_ideal_core_id = m_original_physical_ideal_core_id;
            m_physical_affinity_mask = m_original_physical_affinity_mask;

            if (m_physical_affinity_mask.GetAffinityMask() != old_mask.GetAffinityMask()) {
                const s32 active_core = this->GetActiveCore();

                if (!m_physical_affinity_mask.GetAffinity(active_core)) {
                    if (m_physical_ideal_core_id >= 0) {
                        this->SetActiveCore(m_physical_ideal_core_id);
                    } else {
                        this->SetActiveCore(static_cast<s32>(
                            Common::BitSize<u64>() - 1 -
                            std::countl_zero(m_physical_affinity_mask.GetAffinityMask())));
                    }
                }
                KScheduler::OnThreadAffinityMaskChanged(kernel, this, old_mask, active_core);
            }
        }

        if (!this->IsTerminationRequested()) {
            m_suspend_allowed_flags |= (1 << (static_cast<u32>(SuspendType::Thread) +
                                              static_cast<u32>(ThreadState::SuspendShift)));

            this->UpdateState(kernel);
        }

        ASSERT(m_parent != nullptr);

        for (auto it = m_pinned_waiter_list.begin(); it != m_pinned_waiter_list.end(); it = m_pinned_waiter_list.erase(it)) {
            it->EndWait(kernel, ResultSuccess);
        }
    }

    u16 KThread::GetUserDisableCount(KernelCore& kernel) const {
        if (!this->IsUserThread()) {
            return {};
        }

        auto& memory = this->GetOwnerProcess()->GetMemory();
        return memory.Read16(m_tls_address + offsetof(ThreadLocalRegion, disable_count));
    }

    void KThread::SetInterruptFlag(KernelCore& kernel) {
        if (!this->IsUserThread()) {
            return;
        }

        auto& memory = this->GetOwnerProcess()->GetMemory();
        memory.Write16(m_tls_address + offsetof(ThreadLocalRegion, interrupt_flag), 1);
    }

    void KThread::ClearInterruptFlag(KernelCore& kernel) {
        if (!this->IsUserThread()) {
            return;
        }

        auto& memory = this->GetOwnerProcess()->GetMemory();
        memory.Write16(m_tls_address + offsetof(ThreadLocalRegion, interrupt_flag), 0);
    }

    void KThread::UpdateTlsThreadCpuTime(KernelCore& kernel, s64 switch_tick) {
        if (!this->IsUserThread()) {
            return;
        }
        if (m_tls_address == 0) {
            return;
        }

        const s64 value = this->GetCpuTime() - switch_tick;
        auto& memory = this->GetOwnerProcess()->GetMemory();
        memory.Write64(m_tls_address + offsetof(ThreadLocalRegion, thread_cpu_time), static_cast<u64>(value));
    }

    Result KThread::GetCoreMask(KernelCore& kernel, s32* out_ideal_core, u64* out_affinity_mask) {
        KScopedSchedulerLock sl{kernel};

        *out_ideal_core = m_virtual_ideal_core_id;
        *out_affinity_mask = m_virtual_affinity_mask;

        R_SUCCEED();
    }

    Result KThread::GetPhysicalCoreMask(KernelCore& kernel, s32* out_ideal_core, u64* out_affinity_mask) {
        KScopedSchedulerLock sl{kernel};
        ASSERT(m_num_core_migration_disables >= 0);

        if (m_num_core_migration_disables == 0) {
            *out_ideal_core = m_physical_ideal_core_id;
            *out_affinity_mask = m_physical_affinity_mask.GetAffinityMask();
        } else {
            *out_ideal_core = m_original_physical_ideal_core_id;
            *out_affinity_mask = m_original_physical_affinity_mask.GetAffinityMask();
        }

        R_SUCCEED();
    }

    Result KThread::SetCoreMask(KernelCore& kernel, s32 core_id, u64 v_affinity_mask) {
        ASSERT(m_parent != nullptr);
        ASSERT(v_affinity_mask != 0);
        KScopedLightLock lk(m_activity_pause_lock);

        u64 p_affinity_mask = 0;
        {
            KScopedSchedulerLock sl(kernel);
            ASSERT(m_num_core_migration_disables >= 0);

            if (core_id != Svc::IdealCoreNoUpdate) {
                m_virtual_ideal_core_id = core_id;
            } else {
                core_id = m_virtual_ideal_core_id;
                R_UNLESS(((1ULL << core_id) & v_affinity_mask) != 0, ResultInvalidCombination);
            }

            m_virtual_affinity_mask = v_affinity_mask;

            if (core_id >= 0) {
                core_id = Core::Hardware::VirtualToPhysicalCoreMap[core_id];
            }

            while (v_affinity_mask != 0) {
                const u64 next = std::countr_zero(v_affinity_mask);
                v_affinity_mask &= ~(1ULL << next);
                p_affinity_mask |= (1ULL << Core::Hardware::VirtualToPhysicalCoreMap[next]);
            }

            if (m_num_core_migration_disables == 0) {
                const KAffinityMask old_mask = m_physical_affinity_mask;

                m_physical_ideal_core_id = core_id;
                m_physical_affinity_mask.SetAffinityMask(p_affinity_mask);

                if (m_physical_affinity_mask.GetAffinityMask() != old_mask.GetAffinityMask()) {
                    const s32 active_core = GetActiveCore();

                    if (active_core >= 0 && !m_physical_affinity_mask.GetAffinity(active_core)) {
                        const s32 new_core = static_cast<s32>(
                            m_physical_ideal_core_id >= 0
                                ? m_physical_ideal_core_id
                                : Common::BitSize<u64>() - 1 -
                                      std::countl_zero(m_physical_affinity_mask.GetAffinityMask()));
                        SetActiveCore(new_core);
                    }
                    KScheduler::OnThreadAffinityMaskChanged(kernel, this, old_mask, active_core);
                }
            } else {
                m_original_physical_ideal_core_id = core_id;
                m_original_physical_affinity_mask.SetAffinityMask(p_affinity_mask);
            }
        }

        ThreadQueueImplForKThreadSetProperty wait_queue(kernel, std::addressof(m_pinned_waiter_list));
        {
            bool retry_update{};
            do {
                KScopedSchedulerLock sl(kernel);

                R_SUCCEED_IF(this->IsTerminationRequested());

                retry_update = false;

                bool thread_is_current{};
                s32 thread_core;
                for (thread_core = 0; thread_core < static_cast<s32>(Core::Hardware::NUM_CPU_CORES);
                     ++thread_core) {
                    if (kernel.Scheduler(thread_core).GetSchedulerCurrentThread() == this) {
                        thread_is_current = true;
                        break;
                    }
                     }

                if (thread_is_current && ((1ULL << thread_core) & p_affinity_mask) == 0) {
                    if (this->GetStackParameters().is_pinned) {
                        R_UNLESS(!GetCurrentThread(kernel).IsTerminationRequested(),
                                 ResultTerminationRequested);

                        m_pinned_waiter_list.push_back(GetCurrentThread(kernel));
                        GetCurrentThread(kernel).BeginWait(kernel, std::addressof(wait_queue));
                    } else {
                        retry_update = true;
                    }
                }
            } while (retry_update);
        }

        R_SUCCEED();
    }

    void KThread::SetBasePriority(KernelCore& kernel, s32 value) {
        ASSERT(Svc::HighestThreadPriority <= value && value <= Svc::LowestThreadPriority);

        KScopedSchedulerLock sl{kernel};

        m_base_priority = value;

        RestorePriority(kernel, this);
    }

    KThread* KThread::GetLockOwner(KernelCore& kernel) const {
        return m_waiting_lock_info != nullptr ? m_waiting_lock_info->GetOwner() : nullptr;
    }

    void KThread::IncreaseBasePriority(KernelCore& kernel, s32 priority) {
        ASSERT(Svc::HighestThreadPriority <= priority && priority <= Svc::LowestThreadPriority);
        ASSERT(KScheduler::IsSchedulerLockedByCurrentThread(kernel));
        ASSERT(!this->GetStackParameters().is_pinned);

        if (m_base_priority > priority) {
            m_base_priority = priority;

            RestorePriority(kernel, this);
        }
    }

    void KThread::RequestSuspend(KernelCore& kernel, SuspendType type) {
        KScopedSchedulerLock sl{kernel};

        m_suspend_request_flags |=
            (1U << (static_cast<u32>(ThreadState::SuspendShift) + static_cast<u32>(type)));

        this->TrySuspend(kernel);
    }

    void KThread::Resume(KernelCore& kernel, SuspendType type) {
        KScopedSchedulerLock sl{kernel};

        m_suspend_request_flags &=
            ~(1U << (static_cast<u32>(ThreadState::SuspendShift) + static_cast<u32>(type)));

        this->UpdateState(kernel);
    }

    void KThread::WaitCancel(KernelCore& kernel) {
        KScopedSchedulerLock sl{kernel};

        if (this->GetState() == ThreadState::Waiting && m_cancellable) {
            m_wait_cancelled = false;
            m_wait_queue->CancelWait(kernel, this, ResultCancelled, true);
        } else {
            m_wait_cancelled = true;
        }
    }

    void KThread::TrySuspend(KernelCore& kernel) {
        ASSERT(KScheduler::IsSchedulerLockedByCurrentThread(kernel));
        ASSERT(this->IsSuspendRequested());

        if (this->GetNumKernelWaiters() > 0) {
            return;
        }
        ASSERT(this->GetNumKernelWaiters() == 0);

        this->UpdateState(kernel);
    }

    void KThread::UpdateState(KernelCore& kernel) {
        ASSERT(KScheduler::IsSchedulerLockedByCurrentThread(kernel));

        const ThreadState old_state = m_thread_state.load(std::memory_order_relaxed);
        const auto new_state =
            static_cast<ThreadState>(this->GetSuspendFlags()) | (old_state & ThreadState::Mask);
        m_thread_state.store(new_state, std::memory_order_relaxed);

        if (new_state != old_state) {
            KScheduler::OnThreadStateChanged(kernel, this, old_state);
        }
    }

    void KThread::Continue(KernelCore& kernel) {
        ASSERT(KScheduler::IsSchedulerLockedByCurrentThread(kernel));

        const ThreadState old_state = m_thread_state.load(std::memory_order_relaxed);
        m_thread_state.store(old_state & ThreadState::Mask, std::memory_order_relaxed);

        KScheduler::OnThreadStateChanged(kernel, this, old_state);
    }

    void KThread::CloneFpuStatus(KernelCore& kernel) {
        ASSERT(this->GetOwnerProcess() != nullptr);
        ASSERT(this->GetOwnerProcess() == GetCurrentProcessPointer(kernel));

        kernel.CurrentPhysicalCore().CloneFpuStatus(this);
    }

    Result KThread::SetActivity(KernelCore& kernel, Svc::ThreadActivity activity) {
        KScopedLightLock lk(m_activity_pause_lock);

        {
            KScopedSchedulerLock sl(kernel);

            const auto cur_state = this->GetState();
            R_UNLESS((cur_state == ThreadState::Waiting || cur_state == ThreadState::Runnable),
                     ResultInvalidState);

            if (activity == Svc::ThreadActivity::Paused) {
                R_UNLESS(!this->IsSuspendRequested(SuspendType::Thread), ResultInvalidState);

                this->RequestSuspend(kernel, SuspendType::Thread);
            } else {
                ASSERT(activity == Svc::ThreadActivity::Runnable);

                R_UNLESS(this->IsSuspendRequested(SuspendType::Thread), ResultInvalidState);

                this->Resume(kernel, SuspendType::Thread);
            }
        }

        if (activity == Svc::ThreadActivity::Paused) {
            ThreadQueueImplForKThreadSetProperty wait_queue(kernel,
                                                            std::addressof(m_pinned_waiter_list));

            bool thread_is_current{};
            do {
                KScopedSchedulerLock sl(kernel);

                R_SUCCEED_IF(this->IsTerminationRequested());

                thread_is_current = false;

                if (this->GetStackParameters().is_pinned) {
                    R_UNLESS(!GetCurrentThread(kernel).IsTerminationRequested(),
                             ResultTerminationRequested);

                    m_pinned_waiter_list.push_back(GetCurrentThread(kernel));
                    GetCurrentThread(kernel).BeginWait(kernel, std::addressof(wait_queue));
                } else {
                    for (auto i = 0; i < static_cast<s32>(Core::Hardware::NUM_CPU_CORES); ++i) {
                        if (kernel.Scheduler(i).GetSchedulerCurrentThread() == this) {
                            thread_is_current = true;
                            break;
                        }
                    }
                }
            } while (thread_is_current);
        }

        R_SUCCEED();
    }

    Result KThread::GetThreadContext3(KernelCore& kernel, Svc::ThreadContext* out) {
        KScopedLightLock lk{m_activity_pause_lock};

        {
            KScopedSchedulerLock sl{kernel};

            R_UNLESS(this->IsSuspendRequested(SuspendType::Thread), ResultInvalidState);

            if (!this->IsTerminationRequested()) {
                *out = m_thread_context;

                constexpr u32 El0Aarch64PsrMask = 0xF0000000;
                constexpr u32 El0Aarch32PsrMask = 0xFE0FFE20;

                if (m_parent->Is64Bit()) {
                    out->pstate &= El0Aarch64PsrMask;
                } else {
                    out->pstate &= El0Aarch32PsrMask;
                }
            }
        }

        R_SUCCEED();
    }

    void KThread::AddHeldLock(KernelCore& kernel, LockWithPriorityInheritanceInfo* lock_info) {
        ASSERT(KScheduler::IsSchedulerLockedByCurrentThread(kernel));

        lock_info->SetOwner(this);

        m_held_lock_info_list.push_front(*lock_info);
    }

    KThread::LockWithPriorityInheritanceInfo* KThread::FindHeldLock(KernelCore& kernel, KProcessAddress address_key, bool is_kernel_address_key) {
        ASSERT(KScheduler::IsSchedulerLockedByCurrentThread(kernel));

        for (auto& held_lock : m_held_lock_info_list) {
            if (held_lock.GetAddressKey() == address_key && held_lock.GetIsKernelAddressKey() == is_kernel_address_key) {
                return std::addressof(held_lock);
            }
        }

        return nullptr;
    }

    void KThread::AddWaiterImpl(KernelCore& kernel, KThread* thread) {
        ASSERT(KScheduler::IsSchedulerLockedByCurrentThread(kernel));
        ASSERT(thread->GetConditionVariableTree() == nullptr);

        const auto address_key = thread->GetAddressKey();
        const auto is_kernel_address_key = thread->GetIsKernelAddressKey();

        if (is_kernel_address_key) {
            ASSERT((m_num_kernel_waiters++) >= 0);
            KScheduler::SetSchedulerUpdateNeeded(kernel);
        }

        auto* lock_info = this->FindHeldLock(kernel, address_key, is_kernel_address_key);
        if (lock_info == nullptr) {
            lock_info =
                LockWithPriorityInheritanceInfo::Create(kernel, address_key, is_kernel_address_key);

            this->AddHeldLock(kernel, lock_info);
        }

        lock_info->AddWaiter(thread);
    }

    void KThread::RemoveWaiterImpl(KernelCore& kernel, KThread* thread) {
        ASSERT(KScheduler::IsSchedulerLockedByCurrentThread(kernel));

        if (thread->GetIsKernelAddressKey()) {
            ASSERT((m_num_kernel_waiters--) > 0);
            KScheduler::SetSchedulerUpdateNeeded(kernel);
        }

        auto* lock_info = thread->GetWaitingLockInfo();
        ASSERT(lock_info->GetOwner() == this);

        if (lock_info->RemoveWaiter(thread)) {
            m_held_lock_info_list.erase(m_held_lock_info_list.iterator_to(*lock_info));
            LockWithPriorityInheritanceInfo::Free(kernel, lock_info);
        }
    }

    void KThread::RestorePriority(KernelCore& kernel, KThread* thread) {
        ASSERT(KScheduler::IsSchedulerLockedByCurrentThread(kernel));

        while (thread != nullptr) {
            s32 new_priority = thread->GetBasePriority();
            for (const auto& held_lock : thread->m_held_lock_info_list) {
                new_priority =
                    (std::min)(new_priority, held_lock.GetHighestPriorityWaiter()->GetPriority());
            }

            if (new_priority == thread->GetPriority()) {
                return;
            }

            KThread* const lock_owner = thread->GetLockOwner(kernel);

            if (lock_owner != nullptr) {
                lock_owner->RemoveWaiterImpl(kernel, thread);
            }

            if (auto* cv_tree = thread->GetConditionVariableTree(); cv_tree != nullptr) {
                BeforeUpdatePriority(kernel, cv_tree, thread);
            }

            const s32 old_priority = thread->GetPriority();
            thread->SetPriority(new_priority);

            if (auto* cv_tree = thread->GetConditionVariableTree(); cv_tree != nullptr) {
                AfterUpdatePriority(kernel, cv_tree, thread);
            }

            if (lock_owner != nullptr) {
                lock_owner->AddWaiterImpl(kernel, thread);
            }

            KScheduler::OnThreadPriorityChanged(kernel, thread, old_priority);

            thread = lock_owner;
        }
    }

    void KThread::AddWaiter(KernelCore& kernel, KThread* thread) {
        this->AddWaiterImpl(kernel, thread);

        if (thread->GetPriority() < this->GetPriority()) {
            RestorePriority(kernel, this);
        }
    }

    void KThread::RemoveWaiter(KernelCore& kernel, KThread* thread) {
        this->RemoveWaiterImpl(kernel, thread);

        if (this->GetPriority() == thread->GetPriority() && this->GetPriority() < this->GetBasePriority()) {
            RestorePriority(kernel, this);
        }
    }

    KThread* KThread::RemoveWaiterByKey(KernelCore& kernel, bool* out_has_waiters, KProcessAddress key, bool is_kernel_address_key_) {
        ASSERT(KScheduler::IsSchedulerLockedByCurrentThread(kernel));

        auto* lock_info = this->FindHeldLock(kernel, key, is_kernel_address_key_);
        if (lock_info == nullptr) {
            *out_has_waiters = false;
            return nullptr;
        }

        m_held_lock_info_list.erase(m_held_lock_info_list.iterator_to(*lock_info));

        if (lock_info->GetIsKernelAddressKey()) {
            m_num_kernel_waiters -= lock_info->GetWaiterCount();
            ASSERT(m_num_kernel_waiters >= 0);
            KScheduler::SetSchedulerUpdateNeeded(kernel);
        }

        ASSERT(lock_info->GetWaiterCount() > 0);

        KThread* next_lock_owner = lock_info->GetHighestPriorityWaiter();
        if (lock_info->RemoveWaiter(next_lock_owner)) {
            *out_has_waiters = false;

            LockWithPriorityInheritanceInfo::Free(kernel, lock_info);
        } else {
            *out_has_waiters = true;

            next_lock_owner->AddHeldLock(kernel, lock_info);

            if (lock_info->GetIsKernelAddressKey()) {
                next_lock_owner->m_num_kernel_waiters += lock_info->GetWaiterCount();
                ASSERT(next_lock_owner->m_num_kernel_waiters > 0);

            }
        }

        if (this->GetPriority() == next_lock_owner->GetPriority() &&
            this->GetPriority() < this->GetBasePriority()) {
            RestorePriority(kernel, this);
            }

        return next_lock_owner;
    }

    Result KThread::Run(KernelCore& kernel) {
        while (true) {
            KScopedSchedulerLock lk{kernel};

            R_UNLESS(!this->IsTerminationRequested(), ResultTerminationRequested);
            R_UNLESS(!GetCurrentThread(kernel).IsTerminationRequested(), ResultTerminationRequested);

            R_UNLESS(this->GetState() == ThreadState::Initialized, ResultInvalidState);

            if (GetCurrentThread(kernel).IsSuspended()) {
                GetCurrentThread(kernel).UpdateState(kernel);
                continue;
            }

            if (KProcess* owner = this->GetOwnerProcess(); owner != nullptr) {
                if (this->IsUserThread() && this->IsSuspended()) {
                    this->UpdateState(kernel);
                }
                owner->IncrementRunningThreadCount(kernel);
            }

            this->Open(kernel);

            this->SetState(kernel, ThreadState::Runnable);

            R_SUCCEED();
        }
    }

    void KThread::Exit(KernelCore& kernel) {
        ASSERT(this == GetCurrentThreadPointer(kernel));

        if (m_parent != nullptr) {
            m_parent->GetResourceLimit()->Release(kernel, Kernel::LimitableResource::ThreadCountMax, 0, 1);
            m_resource_limit_release_hint = true;
            m_parent->DecrementRunningThreadCount(kernel);
        }

        {
            KScopedSchedulerLock sl{kernel};

            m_suspend_allowed_flags = 0;
            this->UpdateState(kernel);

            m_suspend_allowed_flags = 0;

            this->StartTermination(kernel);

            KWorkerTaskManager::AddTask(kernel, KWorkerTaskManager::WorkerType::Exit, this);
        }

        UNREACHABLE_MSG("KThread::Exit() would return");
    }

    Result KThread::Terminate(KernelCore& kernel) {
        ASSERT(this != GetCurrentThreadPointer(kernel));

        if (const auto new_state = this->RequestTerminate(kernel); new_state != ThreadState::Terminated) {
            s32 index;
            KSynchronizationObject* objects[] = {this};
            R_TRY(KSynchronizationObject::Wait(kernel, std::addressof(index), objects, 1,
                                               Svc::WaitInfinite));
        }

        R_SUCCEED();
    }

    ThreadState KThread::RequestTerminate(KernelCore& kernel) {
        ASSERT(this != GetCurrentThreadPointer(kernel));

        KScopedSchedulerLock sl{kernel};

        const bool first_request = [&]() -> bool {
            bool expected = false;
            return m_termination_requested.compare_exchange_strong(expected, true);
        }();

        if (first_request) {
            if (this->GetState() == ThreadState::Initialized) {
                m_thread_state = ThreadState::Terminated;
                return ThreadState::Terminated;
            }

            this->RegisterDpc(DpcFlag::Terminating);

            if (this->GetStackParameters().is_pinned) {
                this->GetOwnerProcess()->UnpinThread(kernel, this);
            }

            if (this->IsSuspended()) {
                m_suspend_allowed_flags = 0;
                this->UpdateState(kernel);
            }

            this->IncreaseBasePriority(kernel, TerminatingThreadPriority);

            if (this->GetState() == ThreadState::Runnable) {
                if (const u64 core_mask = m_physical_affinity_mask.GetAffinityMask(); core_mask != 0) {
                    Kernel::KInterruptManager::SendInterProcessorInterrupt(kernel, core_mask);
                }
            }

            if (this->GetState() == ThreadState::Waiting) {
                m_wait_queue->CancelWait(kernel, this, ResultTerminationRequested, true);
            }
        }

        return this->GetState();
    }

    void KThread::TerminateForSaveState(KernelCore& kernel) {
        ASSERT(this != GetCurrentThreadPointer(kernel));

        const auto cur_state = this->GetState();
        if (cur_state == ThreadState::Terminated) {
            return;
        }

        kernel.GlobalSchedulerContext().RemoveThreadIfPresent(this);

        if (cur_state == ThreadState::Initialized) {
            KScopedSchedulerLock sl{kernel};
            this->RequestTerminate(kernel);
            return;
        }

        if (m_parent != nullptr) {
            m_parent->GetResourceLimit()->Release(kernel, LimitableResource::ThreadCountMax, 0, 1);
            m_resource_limit_release_hint = true;
            m_parent->DecrementRunningThreadCount(kernel);
        }

        {
            KScopedSchedulerLock sl{kernel};
            this->RequestTerminate(kernel);
            this->StartTermination(kernel);
        }

        if ((cur_state == ThreadState::Waiting || cur_state == ThreadState::Runnable) &&
            m_svc_entry_snapshot.valid) {
            s32 num_handles = 0;
            const auto svc_id = static_cast<Svc::SvcId>(m_svc_entry_snapshot.svc_number);
            if (svc_id == Svc::SvcId::WaitSynchronization ||
                svc_id == Svc::SvcId::ReplyAndReceive) {
                num_handles = static_cast<s32>(m_svc_entry_snapshot.args[2]);
            } else if (svc_id == Svc::SvcId::ReplyAndReceiveWithUserBuffer) {
                const bool is_64bit = m_parent == nullptr || m_parent->Is64Bit();
                num_handles = static_cast<s32>(m_svc_entry_snapshot.args[is_64bit ? 4 : 0]);
            }
            if (num_handles > 0 && num_handles <= static_cast<s32>(Svc::ArgumentHandleCountMax)) {
                for (s32 i = 0; i < num_handles; ++i) {
                    if (auto* obj = std::exchange(m_sync_object_buffer.sync_objects[i], nullptr);
                        obj != nullptr) {
                        obj->Close(kernel);
                    }
                }
            }
        }

        this->FinishTermination(kernel);
    }

    void KThread::MarkRestoredTerminated(KernelCore& kernel, s32 priority, s32 base_priority) {
        if (m_parent != nullptr) {
            m_parent->GetResourceLimit()->Release(kernel, LimitableResource::ThreadCountMax, 0, 1);
            m_resource_limit_release_hint = true;
        }

        KScopedSchedulerLock sl{kernel};
        m_termination_requested = true;
        m_signaled = true;
        m_priority = priority;
        m_base_priority = base_priority;
        m_suspend_allowed_flags = 0;
        m_thread_state.store(ThreadState::Terminated, std::memory_order_relaxed);
        this->RegisterDpc(DpcFlag::Terminated);
    }

    Result KThread::Sleep(KernelCore& kernel, s64 timeout) {
        ASSERT(!KScheduler::IsSchedulerLockedByCurrentThread(kernel));
        ASSERT(this == GetCurrentThreadPointer(kernel));
        ASSERT(timeout > 0);

        ThreadQueueImplForKThreadSleep wait_queue(kernel);
        KHardwareTimer* timer{};
        {
            KScopedSchedulerLockAndSleep slp(kernel, std::addressof(timer), this, timeout);

            if (this->IsTerminationRequested()) {
                slp.CancelSleep();
                R_THROW(ResultTerminationRequested);
            }

            wait_queue.SetHardwareTimer(timer);
            this->BeginWait(kernel, std::addressof(wait_queue));
            this->SetWaitReasonForDebugging(ThreadWaitReasonForDebugging::Sleep);
        }

        R_SUCCEED();
    }

    void KThread::RequestDummyThreadWait(KernelCore& kernel) {
        ASSERT(KScheduler::IsSchedulerLockedByCurrentThread(kernel));
        ASSERT(this->IsDummyThread());

        std::scoped_lock lock{m_dummy_thread_mutex};
        m_dummy_thread_runnable = false;
    }

    void KThread::DummyThreadBeginWait(KernelCore& kernel) {
        if (!this->IsDummyThread() || kernel.IsPhantomModeForSingleCore()) {
            return;
        }

        std::unique_lock lock{m_dummy_thread_mutex};
        m_dummy_thread_cv.wait(lock, [this] { return m_dummy_thread_runnable; });
    }

    void KThread::DummyThreadEndWait(KernelCore& kernel) {
        ASSERT(KScheduler::IsSchedulerLockedByCurrentThread(kernel));
        ASSERT(this->IsDummyThread());

        {
            std::scoped_lock lock{m_dummy_thread_mutex};
            m_dummy_thread_runnable = true;
        }
        m_dummy_thread_cv.notify_one();
    }

    void KThread::BeginWait(KernelCore& kernel, KThreadQueue* queue) {
        this->SetState(kernel, ThreadState::Waiting);

        m_wait_queue = queue;
    }

    void KThread::NotifyAvailable(KernelCore& kernel, KSynchronizationObject* signaled_object, Result wait_result) {
        KScopedSchedulerLock sl(kernel);
        if (this->GetState() == ThreadState::Waiting) {
            m_wait_queue->NotifyAvailable(kernel, this, signaled_object, wait_result);
        }
    }

    void KThread::EndWait(KernelCore& kernel, Result wait_result) {
        KScopedSchedulerLock sl(kernel);
        if (this->GetState() == ThreadState::Waiting) {
            if (m_wait_queue == nullptr) {
                ASSERT_MSG(false, "wait_queue is nullptr!");
                return;
            }

            m_wait_queue->EndWait(kernel, this, wait_result);
        }
    }

    void KThread::CancelWait(KernelCore& kernel, Result wait_result, bool cancel_timer_task) {
        KScopedSchedulerLock sl(kernel);
        if (this->GetState() == ThreadState::Waiting) {
            m_wait_queue->CancelWait(kernel, this, wait_result, cancel_timer_task);
        }
    }

    void KThread::SetState(KernelCore& kernel, ThreadState state) {
        KScopedSchedulerLock sl{kernel};
        this->SetWaitReasonForDebugging({});
        const ThreadState old_state = m_thread_state.load(std::memory_order_relaxed);
        m_thread_state.store(
            static_cast<ThreadState>((old_state & ~ThreadState::Mask) | (state & ThreadState::Mask)),
            std::memory_order_relaxed);
        if (m_thread_state.load(std::memory_order_relaxed) != old_state) {
            KScheduler::OnThreadStateChanged(kernel, this, old_state);
        }
    }

    std::shared_ptr<Common::Fiber>& KThread::GetHostContext() {
        return m_host_context;
    }

    void SetCurrentThread(KernelCore& kernel, KThread* thread) {
        kernel.SetCurrentEmuThread(thread);
    }

    KThread* GetCurrentThreadPointer(KernelCore& kernel) {
        return kernel.GetCurrentEmuThread();
    }

    KThread& GetCurrentThread(KernelCore& kernel) {
        return *GetCurrentThreadPointer(kernel);
    }

    KProcess* GetCurrentProcessPointer(KernelCore& kernel) {
        return GetCurrentThread(kernel).GetOwnerProcess();
    }

    KProcess& GetCurrentProcess(KernelCore& kernel) {
        return *GetCurrentProcessPointer(kernel);
    }

    s32 GetCurrentCoreId(KernelCore& kernel) {
        return GetCurrentThread(kernel).GetCurrentCore();
    }

    Core::Memory::Memory& GetCurrentMemory(KernelCore& kernel) {
        return GetCurrentProcess(kernel).GetMemory();
    }

    KScopedDisableDispatch::~KScopedDisableDispatch() {
        if (m_kernel.IsShuttingDown()) {
            return;
        }

        if (GetCurrentThread(m_kernel).GetDisableDispatchCount() <= 1) {
            auto* scheduler = m_kernel.CurrentScheduler();

            if (scheduler && !m_kernel.IsPhantomModeForSingleCore()) {
                scheduler->RescheduleCurrentCore(m_kernel);
            } else {
                KScheduler::RescheduleCurrentHLEThread(m_kernel);
            }
        } else {
            GetCurrentThread(m_kernel).EnableDispatch(m_kernel);
        }
    }
}
