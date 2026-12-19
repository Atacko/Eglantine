// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>

#include "common/assert.h"
#include "core/det_mode.h"
#include "core/hardware_properties.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/kernel/k_thread.h"
#include "core/hle/kernel/k_worker_task.h"
#include "core/hle/kernel/k_worker_task_manager.h"
#include "core/hle/kernel/k_scheduler.h"
#include "core/hle/kernel/kernel.h"

namespace Kernel {

KWorkerTask::KWorkerTask(KernelCore& kernel) : KSynchronizationObject{kernel} {}

void KWorkerTask::DoWorkerTask(KernelCore& kernel) {
    if (auto* const thread = this->DynamicCast<KThread*>(); thread != nullptr) {
        return thread->DoWorkerTaskImpl(kernel);
    } else {
        auto* const process = this->DynamicCast<KProcess*>();
        ASSERT(process != nullptr);

        return process->DoWorkerTaskImpl(kernel);
    }
}

KWorkerTaskManager::KWorkerTaskManager() : m_waiting_thread(1, "KWorkerTaskManager") {}

void KWorkerTaskManager::AddTask(KernelCore& kernel, WorkerType type, KWorkerTask* task) {
    ASSERT(type <= WorkerType::Count);
    kernel.WorkerTaskManager().AddTask(kernel, task);
}

void KWorkerTaskManager::AddTask(KernelCore& kernel, KWorkerTask* task) {
    if (Core::Det::ModeActive() && task->DynamicCast<KThread*>() != nullptr) {
        std::scoped_lock lk{m_det_mutex};
        m_det_tasks.push_back(task);
        return;
    }
    KScopedSchedulerLock sl(kernel);
    m_waiting_thread.QueueWork([&kernel, task]() {
        task->DoWorkerTask(kernel);
    });
}

void KWorkerTaskManager::RunDeterministicTasks(KernelCore& kernel) {
    std::vector<KWorkerTask*> ready;
    {
        std::scoped_lock lk{m_det_mutex};
        if (m_det_tasks.empty()) {
            return;
        }
        const auto running = [&kernel](KWorkerTask* task) {
            for (std::size_t i = 0; i < Core::Hardware::NUM_CPU_CORES; ++i) {
                if (kernel.Scheduler(i).GetSchedulerCurrentThread() == task) {
                    return true;
                }
            }
            return false;
        };
        const auto split = std::stable_partition(m_det_tasks.begin(), m_det_tasks.end(), running);
        ready.assign(split, m_det_tasks.end());
        m_det_tasks.erase(split, m_det_tasks.end());
    }
    for (KWorkerTask* task : ready) {
        task->DoWorkerTask(kernel);
    }
}

void KWorkerTaskManager::ReleaseDeterministicTasks(KernelCore& kernel) {
    std::vector<KWorkerTask*> tasks;
    {
        std::scoped_lock lk{m_det_mutex};
        tasks.swap(m_det_tasks);
    }
    if (tasks.empty()) {
        return;
    }
    {
        KScopedSchedulerLock sl(kernel);
        for (KWorkerTask* task : tasks) {
            m_waiting_thread.QueueWork([&kernel, task]() {
                task->DoWorkerTask(kernel);
            });
        }
    }
    m_waiting_thread.WaitForRequests();
}

}
