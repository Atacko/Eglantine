// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <optional>

#include "common/alignment.h"
#include "core/arm/exclusive_monitor.h"
#include "core/core.h"
#include "core/hle/kernel/k_condition_variable.h"
#include "core/hle/kernel/k_light_lock.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/kernel/k_scheduler.h"
#include "core/hle/kernel/k_scoped_scheduler_lock_and_sleep.h"
#include "core/hle/kernel/k_thread.h"
#include "core/hle/kernel/k_thread_queue.h"
#include "core/hle/kernel/kernel.h"
#include "core/hle/kernel/svc_common.h"
#include "core/hle/kernel/svc_results.h"
#include "core/memory.h"

namespace Kernel {

namespace {

bool ReadFromUser(KernelCore& kernel, u32* out, KProcessAddress address) {
    *out = GetCurrentMemory(kernel).Read32(GetInteger(address));
    return true;
}

bool WriteToUser(KernelCore& kernel, KProcessAddress address, u32 val) {
    GetCurrentMemory(kernel).Write32(GetInteger(address), val);
    return true;
}

bool UpdateLockAtomic(KernelCore& kernel, u32* out, KProcessAddress address, u32 if_zero,
                      u32 new_orr_mask) {
    auto& monitor = GetCurrentProcess(kernel).GetExclusiveMonitor();
    const auto current_core = kernel.CurrentPhysicalCoreIndex();

    u32 expected{};

    while (true) {
        expected = monitor.ExclusiveRead32(current_core, GetInteger(address));

        u32 value = expected | new_orr_mask;

        if (!expected) {
            value = if_zero;
        }

        if (monitor.ExclusiveWrite32(current_core, GetInteger(address), value)) {
            break;
        }

    }

    *out = expected;
    return true;
}

class ThreadQueueImplForKConditionVariableWaitForAddress final : public KThreadQueue {
public:
    explicit ThreadQueueImplForKConditionVariableWaitForAddress(KernelCore& kernel)
        : KThreadQueue(kernel)
    {}

    virtual void CancelWait(KernelCore& kernel, KThread* waiting_thread, Result wait_result, bool cancel_timer_task) override {
        waiting_thread->GetLockOwner(kernel)->RemoveWaiter(kernel, waiting_thread);

        KThreadQueue::CancelWait(kernel, waiting_thread, wait_result, cancel_timer_task);
    }
};

class ThreadQueueImplForKConditionVariableWaitConditionVariable final : public KThreadQueue {
private:
    KConditionVariable::ThreadTree* m_tree;

public:
    explicit ThreadQueueImplForKConditionVariableWaitConditionVariable(KernelCore& kernel, KConditionVariable::ThreadTree* t)
        : KThreadQueue(kernel)
        , m_tree(t)
    {}

    void CancelWait(KernelCore& kernel, KThread* waiting_thread, Result wait_result, bool cancel_timer_task) override {
        if (KThread* owner = waiting_thread->GetLockOwner(kernel); owner != nullptr) {
            owner->RemoveWaiter(kernel, waiting_thread);
        }

        if (waiting_thread->IsWaitingForConditionVariable()) {
            m_tree->erase(m_tree->iterator_to(*waiting_thread));
            waiting_thread->ClearConditionVariable();
        }

        KThreadQueue::CancelWait(kernel, waiting_thread, wait_result, cancel_timer_task);
    }
};

}

KConditionVariable::KConditionVariable(Core::System& system)
    : m_system{system}
{}

KConditionVariable::~KConditionVariable() = default;

Result KConditionVariable::SignalToAddress(KernelCore& kernel, KProcessAddress addr) {
    KThread* owner_thread = GetCurrentThreadPointer(kernel);

    {
        KScopedSchedulerLock sl(kernel);

        bool has_waiters{};
        KThread* const next_owner_thread = owner_thread->RemoveUserWaiterByKey(kernel, std::addressof(has_waiters), addr);

        u32 next_value{};
        if (next_owner_thread != nullptr) {
            next_value = next_owner_thread->GetAddressKeyValue();
            if (has_waiters) {
                next_value |= Svc::HandleWaitMask;
            }
        }

        std::atomic_thread_fence(std::memory_order_seq_cst);

        Result result{ResultSuccess};
        if (WriteToUser(kernel, addr, next_value)) {
            result = ResultSuccess;
        } else {
            result = ResultInvalidCurrentMemory;
        }

        if (next_owner_thread != nullptr) {
            next_owner_thread->EndWait(kernel, result);
        }

        R_RETURN(result);
    }
}

Result KConditionVariable::WaitForAddress(KernelCore& kernel, Handle handle, KProcessAddress addr, u32 value) {
    KThread* cur_thread = GetCurrentThreadPointer(kernel);
    ThreadQueueImplForKConditionVariableWaitForAddress wait_queue(kernel);

    KThread* owner_thread{};
    {
        KScopedSchedulerLock sl(kernel);

        R_UNLESS(!cur_thread->IsTerminationRequested(), ResultTerminationRequested);

        u32 test_tag{};
        R_UNLESS(ReadFromUser(kernel, std::addressof(test_tag), addr), ResultInvalidCurrentMemory);

        R_SUCCEED_IF(test_tag != (handle | Svc::HandleWaitMask));

        owner_thread = GetCurrentProcess(kernel)
            .GetHandleTable()
            .GetObjectWithoutPseudoHandle<KThread>(kernel, handle)
            .ReleasePointerUnsafe();
        R_UNLESS(owner_thread != nullptr, ResultInvalidHandle);

        cur_thread->SetUserAddressKey(addr, value);
        owner_thread->AddWaiter(kernel, cur_thread);

        cur_thread->BeginWait(kernel, std::addressof(wait_queue));
        cur_thread->SetWaitReasonForDebugging(ThreadWaitReasonForDebugging::ConditionVar);
    }

    owner_thread->Close(kernel);

    R_RETURN(cur_thread->GetWaitResult());
}

void KConditionVariable::SignalImpl(KernelCore& kernel, KThread* thread) {
    ASSERT(KScheduler::IsSchedulerLockedByCurrentThread(kernel));

    KProcessAddress address = thread->GetAddressKey();
    u32 own_tag = thread->GetAddressKeyValue();

    u32 prev_tag{};
    bool can_access{};
    {

        can_access = true;
        if (can_access) {
            UpdateLockAtomic(kernel, std::addressof(prev_tag), address, own_tag, Svc::HandleWaitMask);
        }
    }

    if (can_access) {
        if (prev_tag == Svc::InvalidHandle) {
            thread->EndWait(kernel, ResultSuccess);
        } else {
            KThread* owner_thread = GetCurrentProcess(kernel)
                .GetHandleTable()
                .GetObjectWithoutPseudoHandle<KThread>(kernel, Handle(prev_tag & ~Svc::HandleWaitMask))
                .ReleasePointerUnsafe();

            if (owner_thread) {
                owner_thread->AddWaiter(kernel, thread);
                owner_thread->Close(kernel);
            } else {
                thread->EndWait(kernel, ResultInvalidState);
            }
        }
    } else {
        thread->EndWait(kernel, ResultInvalidCurrentMemory);
    }
}

void KConditionVariable::Signal(u64 cv_key, s32 count) {
    s32 num_waiters{};
    {
        std::optional<KScopedLightLock> list_lock;
        if (m_has_restore_waiters.load(std::memory_order_acquire)) {
            list_lock.emplace(GetCurrentProcess(m_system.Kernel()).GetListLock());
        }
        KScopedSchedulerLock sl(m_system.Kernel());

        auto it = m_tree.nfind_key({cv_key, -1});
        const auto rw = m_restore_waiters.empty() ? m_restore_waiters.end()
                                                  : m_restore_waiters.find(cv_key);
        if (rw != m_restore_waiters.end() && list_lock) {
            for (auto& thread : GetCurrentProcess(m_system.Kernel()).GetThreadList()) {
                const u64 tid = thread.GetThreadId();
                for (auto& waiter : rw->second) {
                    if (waiter.thread_id == tid) {
                        waiter.priority = thread.GetPriority();
                    }
                }
            }
        }
        auto next_unsignaled = [&]() -> RestoreWaiter* {
            if (rw == m_restore_waiters.end()) {
                return nullptr;
            }
            RestoreWaiter* best = nullptr;
            for (auto& waiter : rw->second) {
                if (!waiter.signaled && (best == nullptr || waiter.priority < best->priority)) {
                    best = std::addressof(waiter);
                }
            }
            return best;
        };
        while (count <= 0 || num_waiters < count) {
            const bool has_tree = (it != m_tree.end()) && (it->GetConditionVariableKey() == cv_key);
            RestoreWaiter* pending = next_unsignaled();
            if (!has_tree && pending == nullptr) {
                break;
            }
            if (pending != nullptr && (!has_tree || pending->priority < it->GetPriority())) {
                pending->signaled = true;
                LOG_INFO(Kernel,
                         "Save state: cv {:#x} signalled before restored waiter {:#x} "
                         "(prio {}) re-entered; kept for it",
                         cv_key, pending->thread_id, pending->priority);
            } else {
                KThread* target_thread = std::addressof(*it);

                it = m_tree.erase(it);
                target_thread->ClearConditionVariable();

                this->SignalImpl(m_system.Kernel(), target_thread);
            }

            ++num_waiters;
        }

        const bool restore_waiters_left = next_unsignaled() != nullptr;

        if ((it == m_tree.end() || it->GetConditionVariableKey() != cv_key) &&
            !restore_waiters_left) {
            constexpr u32 HasNoWaiterFlag = 0;
            WriteToUser(m_system.Kernel(), cv_key, HasNoWaiterFlag);
        }
    }
}

Result KConditionVariable::Wait(KProcessAddress addr, u64 key, u32 value, s64 timeout) {
    KThread* cur_thread = GetCurrentThreadPointer(m_system.Kernel());
    KHardwareTimer* timer{};
    ThreadQueueImplForKConditionVariableWaitConditionVariable wait_queue(m_system.Kernel(),
                                                                         std::addressof(m_tree));

    {
        KScopedSchedulerLockAndSleep slp(m_system.Kernel(), std::addressof(timer), cur_thread, timeout);

        if (cur_thread->IsTerminationRequested()) {
            slp.CancelSleep();
            R_THROW(ResultTerminationRequested);
        }

        bool handed_off = false;
        if (cur_thread->TakeCvWaitRestorePending()) {
            bool was_signaled = false;
            if (const auto rw = m_restore_waiters.find(key); rw != m_restore_waiters.end()) {
                const u64 tid = cur_thread->GetThreadId();
                const auto entry = std::find_if(
                    rw->second.begin(), rw->second.end(),
                    [tid](const RestoreWaiter& waiter) { return waiter.thread_id == tid; });
                if (entry != rw->second.end()) {
                    was_signaled = entry->signaled;
                    rw->second.erase(entry);
                    if (rw->second.empty()) {
                        m_restore_waiters.erase(rw);
                        m_has_restore_waiters.store(!m_restore_waiters.empty(),
                                                    std::memory_order_release);
                    }
                }
            }
            if (was_signaled) {
                LOG_INFO(Kernel,
                         "Save state: thread {:#x} re-entered cv {:#x} and takes the signal kept "
                         "for it",
                         cur_thread->GetThreadId(), key);
                cur_thread->SetUserAddressKey(addr, value);
                u32 prev_tag{};
                if (!UpdateLockAtomic(m_system.Kernel(), std::addressof(prev_tag), addr, value,
                                      Svc::HandleWaitMask)) {
                    slp.CancelSleep();
                    R_THROW(ResultInvalidCurrentMemory);
                }
                if (prev_tag == Svc::InvalidHandle) {
                    slp.CancelSleep();
                    R_SUCCEED();
                }
                KThread* owner_thread =
                    GetCurrentProcess(m_system.Kernel())
                        .GetHandleTable()
                        .GetObjectWithoutPseudoHandle<KThread>(
                            m_system.Kernel(), Handle(prev_tag & ~Svc::HandleWaitMask))
                        .ReleasePointerUnsafe();
                if (owner_thread == nullptr) {
                    slp.CancelSleep();
                    R_THROW(ResultInvalidState);
                }
                owner_thread->AddWaiter(m_system.Kernel(), cur_thread);
                owner_thread->Close(m_system.Kernel());
                wait_queue.SetHardwareTimer(timer);
                cur_thread->BeginWait(m_system.Kernel(), std::addressof(wait_queue));
                cur_thread->SetWaitReasonForDebugging(ThreadWaitReasonForDebugging::ConditionVar);
                handed_off = true;
            }
            if (!handed_off) {
                constexpr u32 HasWaiterFlag = 1;
                WriteToUser(m_system.Kernel(), key, HasWaiterFlag);
                std::atomic_thread_fence(std::memory_order_seq_cst);
            }
        } else {
            bool has_waiters{};
            KThread* next_owner_thread =
                cur_thread->RemoveUserWaiterByKey(m_system.Kernel(), std::addressof(has_waiters), addr);

            u32 next_value{};
            if (next_owner_thread != nullptr) {
                next_value = next_owner_thread->GetAddressKeyValue();
                if (has_waiters) {
                    next_value |= Svc::HandleWaitMask;
                }

                next_owner_thread->EndWait(m_system.Kernel(), ResultSuccess);
            }

            {
                constexpr u32 HasWaiterFlag = 1;
                WriteToUser(m_system.Kernel(), key, HasWaiterFlag);
                std::atomic_thread_fence(std::memory_order_seq_cst);
            }

            if (!WriteToUser(m_system.Kernel(), addr, next_value)) {
                slp.CancelSleep();
                R_THROW(ResultInvalidCurrentMemory);
            }
        }

        if (!handed_off) {
        R_UNLESS(timeout != 0, ResultTimedOut);

        cur_thread->SetConditionVariable(std::addressof(m_tree), addr, key, value);
        m_tree.insert(*cur_thread);

        wait_queue.SetHardwareTimer(timer);
        cur_thread->BeginWait(m_system.Kernel(), std::addressof(wait_queue));
        cur_thread->SetWaitReasonForDebugging(ThreadWaitReasonForDebugging::ConditionVar);
        }
    }

    R_RETURN(cur_thread->GetWaitResult());
}

void KConditionVariable::BeginSaveStateRestore() {
    m_restore_waiters.clear();
    m_has_restore_waiters.store(false, std::memory_order_release);
}

void KConditionVariable::AddSaveStateRestoreWaiter(u64 cv_key, u64 thread_id, s32 priority) {
    auto& waiters = m_restore_waiters[Common::AlignDown(cv_key, sizeof(u32))];
    const auto pos = std::lower_bound(
        waiters.begin(), waiters.end(), priority,
        [](const RestoreWaiter& waiter, s32 prio) { return waiter.priority < prio; });
    waiters.insert(pos, RestoreWaiter{
                            .thread_id = thread_id,
                            .priority = priority,
                            .signaled = false,
                        });
    m_has_restore_waiters.store(true, std::memory_order_release);
}

}
