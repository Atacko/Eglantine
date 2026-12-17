// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: 2021 Citra Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/scope_exit.h"
#include "core/hle/kernel/k_client_port.h"
#include "core/hle/kernel/k_light_session.h"
#include "core/hle/kernel/k_port.h"
#include "core/hle/kernel/k_scheduler.h"
#include "core/hle/kernel/k_scoped_resource_reservation.h"
#include "core/hle/kernel/k_session.h"
#include "core/hle/kernel/svc_results.h"

namespace Kernel {

KClientPort::KClientPort(KernelCore& kernel) : KSynchronizationObject{kernel} {}
KClientPort::~KClientPort() = default;

void KClientPort::Initialize(KernelCore& kernel, KPort* parent, s32 max_sessions) {
    m_num_sessions = 0;
    m_peak_sessions = 0;
    m_parent = parent;
    m_max_sessions = max_sessions;
}

void KClientPort::OnSessionFinalized(KernelCore& kernel) {
    KScopedSchedulerLock sl{kernel};

    if (const auto prev = m_num_sessions--; prev == m_max_sessions) {
        this->NotifyAvailable(kernel);
    }
}

void KClientPort::OnServerClosed(KernelCore& kernel) {}

bool KClientPort::IsLight(KernelCore& kernel) const {
    return this->GetParent()->IsLight();
}

bool KClientPort::IsServerClosed(KernelCore& kernel) const {
    return this->GetParent()->IsServerClosed(kernel);
}

void KClientPort::Destroy(KernelCore& kernel) {
    m_parent->OnClientClosed(kernel);

    m_parent->Close(kernel);
}

bool KClientPort::IsSignaled(KernelCore& kernel) const {
    return m_num_sessions.load() < m_max_sessions;
}

Result KClientPort::CreateSession(KernelCore& kernel, KClientSession** out) {
    KSession* session{};

    KScopedResourceReservation session_reservation(kernel, GetCurrentProcessPointer(kernel),
                                                   LimitableResource::SessionCountMax);
    R_UNLESS(session_reservation.Succeeded(), ResultLimitReached);

    session = KSession::Create(kernel);

    R_UNLESS(session != nullptr, ResultOutOfResource);

    {
        ON_RESULT_FAILURE {
            session->Close(kernel);
        };

        s32 new_sessions{};
        {
            const auto max = m_max_sessions;
            auto cur_sessions = m_num_sessions.load(std::memory_order_acquire);
            do {
                R_UNLESS(cur_sessions < max, ResultOutOfSessions);
                new_sessions = cur_sessions + 1;
            } while (!m_num_sessions.compare_exchange_weak(cur_sessions, new_sessions,
                                                           std::memory_order_relaxed));
        }

        {
            auto peak = m_peak_sessions.load(std::memory_order_acquire);
            do {
                if (peak >= new_sessions) {
                    break;
                }
            } while (!m_peak_sessions.compare_exchange_weak(peak, new_sessions,
                                                            std::memory_order_relaxed));
        }
    }

    session->Initialize(kernel, this, m_parent->GetName());

    session_reservation.Commit();

    KSession::Register(kernel, session);
    ON_RESULT_FAILURE {
        session->GetClientSession().Close(kernel);
        session->GetServerSession().Close(kernel);
    };

    R_TRY(m_parent->EnqueueSession(kernel, std::addressof(session->GetServerSession())));

    *out = std::addressof(session->GetClientSession());
    R_SUCCEED();
}

Result KClientPort::CreateLightSession(KernelCore& kernel, KLightClientSession** out) {
    KLightSession* session{};

    KScopedResourceReservation session_reservation(kernel, GetCurrentProcessPointer(kernel), Svc::LimitableResource::SessionCountMax);
    R_UNLESS(session_reservation.Succeeded(), ResultLimitReached);

    session = KLightSession::Create(kernel);

    R_UNLESS(session != nullptr, ResultOutOfResource);

    {
        ON_RESULT_FAILURE {
            session->Close(kernel);
        };

        s32 new_sessions;
        {
            const auto max = m_max_sessions;
            auto cur_sessions = m_num_sessions.load(std::memory_order_acquire);
            do {
                R_UNLESS(cur_sessions < max, ResultOutOfSessions);
                new_sessions = cur_sessions + 1;
            } while (!m_num_sessions.compare_exchange_weak(cur_sessions, new_sessions,
                                                           std::memory_order_relaxed));
        }

        {
            auto peak = m_peak_sessions.load(std::memory_order_acquire);
            do {
                if (peak >= new_sessions) {
                    break;
                }
            } while (!m_peak_sessions.compare_exchange_weak(peak, new_sessions,
                                                            std::memory_order_relaxed));
        }
    }

    session->Initialize(kernel, this, m_parent->GetName());

    session_reservation.Commit();

    KLightSession::Register(kernel, session);
    ON_RESULT_FAILURE {
        session->GetClientSession().Close(kernel);
        session->GetServerSession().Close(kernel);
    };

    R_TRY(m_parent->EnqueueSession(kernel, std::addressof(session->GetServerSession())));

    *out = std::addressof(session->GetClientSession());
    R_SUCCEED();
}

}
