// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "core/hle/kernel/k_light_server_session.h"
#include "core/hle/kernel/k_light_session.h"
#include "core/hle/kernel/k_thread.h"
#include "core/hle/kernel/k_thread_queue.h"
#include "core/hle/kernel/svc_results.h"

namespace Kernel {

namespace {

constexpr u64 InvalidThreadId = (std::numeric_limits<u64>::max)();

class ThreadQueueImplForKLightServerSessionRequest final : public KThreadQueue {
private:
    KThread::WaiterList* m_wait_list;

public:
    ThreadQueueImplForKLightServerSessionRequest(KernelCore& kernel, KThread::WaiterList* wl)
        : KThreadQueue(kernel), m_wait_list(wl) {}

    virtual void EndWait(KernelCore& kernel, KThread* waiting_thread, Result wait_result) override {
        m_wait_list->erase(m_wait_list->iterator_to(*waiting_thread));

        KThreadQueue::EndWait(kernel, waiting_thread, wait_result);
    }

    virtual void CancelWait(KernelCore& kernel, KThread* waiting_thread, Result wait_result, bool cancel_timer_task) override {
        m_wait_list->erase(m_wait_list->iterator_to(*waiting_thread));

        KThreadQueue::CancelWait(kernel, waiting_thread, wait_result, cancel_timer_task);
    }
};

class ThreadQueueImplForKLightServerSessionReceive final : public KThreadQueue {
private:
    KThread** m_server_thread;

public:
    ThreadQueueImplForKLightServerSessionReceive(KernelCore& kernel, KThread** st)
        : KThreadQueue(kernel)
        , m_server_thread(st)
    {}

    virtual void EndWait(KernelCore& kernel, KThread* waiting_thread, Result wait_result) override {
        *m_server_thread = nullptr;

        waiting_thread->ClearCancellable();

        KThreadQueue::EndWait(kernel, waiting_thread, wait_result);
    }

    virtual void CancelWait(KernelCore& kernel, KThread* waiting_thread, Result wait_result, bool cancel_timer_task) override {
        *m_server_thread = nullptr;

        waiting_thread->ClearCancellable();

        KThreadQueue::CancelWait(kernel, waiting_thread, wait_result, cancel_timer_task);
    }
};

}

KLightServerSession::KLightServerSession(KernelCore& kernel) : KAutoObject(kernel) {}
KLightServerSession::~KLightServerSession() = default;

void KLightServerSession::Destroy(KernelCore& kernel) {
    this->CleanupRequests(kernel);
    m_parent->OnServerClosed(kernel);
}

void KLightServerSession::OnClientClosed(KernelCore& kernel) {
    this->CleanupRequests(kernel);
}

Result KLightServerSession::OnRequest(KernelCore& kernel, KThread* request_thread) {
    ThreadQueueImplForKLightServerSessionRequest wait_queue(kernel, std::addressof(m_request_list));
    {
        KScopedSchedulerLock sl(kernel);

        R_UNLESS(!m_parent->IsServerClosed(), ResultSessionClosed);

        R_UNLESS(!request_thread->IsTerminationRequested(), ResultTerminationRequested);

        m_request_list.push_back(*request_thread);

        request_thread->SetWaitReasonForDebugging(ThreadWaitReasonForDebugging::IPC);
        request_thread->BeginWait(kernel, std::addressof(wait_queue));

        if (m_server_thread != nullptr) {
            m_server_thread->EndWait(kernel, ResultSuccess);
        }
    }

    R_RETURN(request_thread->GetWaitResult());
}

Result KLightServerSession::ReplyAndReceive(KernelCore& kernel, u32* data) {
    GetCurrentThread(kernel).SetLightSessionData(data);

    if (data[0] & KLightSession::ReplyFlag) {
        KScopedSchedulerLock sl(kernel);

        R_UNLESS(!m_parent->IsClientClosed(), ResultSessionClosed);
        R_UNLESS(!m_parent->IsServerClosed(), ResultSessionClosed);

        R_UNLESS(m_current_request != nullptr, ResultInvalidState);

        R_UNLESS(m_server_thread_id == GetCurrentThread(kernel).GetId(), ResultInvalidState);

        if (!m_current_request->IsTerminationRequested()) {
            std::memcpy(m_current_request->GetLightSessionData(), GetCurrentThread(kernel).GetLightSessionData(), KLightSession::DataSize);
            m_current_request->EndWait(kernel, ResultSuccess);
        }

        m_current_request->Close(kernel);

        m_current_request = nullptr;
        m_server_thread_id = InvalidThreadId;
    }

    ThreadQueueImplForKLightServerSessionReceive wait_queue(kernel, std::addressof(m_server_thread));

    while (true) {
        {
            KScopedSchedulerLock sl(kernel);

            R_UNLESS(m_server_thread == nullptr, ResultInvalidState);
            R_UNLESS(m_server_thread_id == InvalidThreadId, ResultInvalidState);

            R_UNLESS(!m_parent->IsClientClosed(), ResultSessionClosed);
            R_UNLESS(!m_parent->IsServerClosed(), ResultSessionClosed);

            R_UNLESS(!GetCurrentThread(kernel).IsTerminationRequested(), ResultTerminationRequested);

            if (auto head = m_request_list.begin(); head != m_request_list.end()) {
                m_current_request = std::addressof(*head);
                m_current_request->Open(kernel);

                m_server_thread_id = GetCurrentThread(kernel).GetId();

                std::memcpy(GetCurrentThread(kernel).GetLightSessionData(),
                            m_current_request->GetLightSessionData(), KLightSession::DataSize);

                R_SUCCEED();
            }


            if (GetCurrentThread(kernel).IsWaitCancelled()) {
                GetCurrentThread(kernel).ClearWaitCancelled();
                R_THROW(ResultCancelled);
            }

            GetCurrentThread(kernel).SetCancellable();

            m_server_thread = GetCurrentThreadPointer(kernel);
            GetCurrentThread(kernel).SetWaitReasonForDebugging(ThreadWaitReasonForDebugging::IPC);
            GetCurrentThread(kernel).BeginWait(kernel, std::addressof(wait_queue));
        }

        R_TRY(GetCurrentThread(kernel).GetWaitResult());
    }
}

void KLightServerSession::CleanupRequests(KernelCore& kernel) {
    {
        KScopedSchedulerLock sl(kernel);

        if (m_current_request != nullptr) {
            if (!m_current_request->IsTerminationRequested()) {
                m_current_request->EndWait(kernel, ResultSessionClosed);
            }

            m_current_request->Close(kernel);
            m_current_request = nullptr;
            m_server_thread_id = InvalidThreadId;
        }

        for (auto& thread : m_request_list) {
            thread.EndWait(kernel, ResultSessionClosed);
        }

        if (m_server_thread != nullptr) {
            m_server_thread->EndWait(kernel, ResultSessionClosed);
        }
    }
}

}
