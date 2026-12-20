// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <tuple>
#include "common/assert.h"
#include "core/hle/kernel/k_client_port.h"
#include "core/hle/kernel/k_port.h"
#include "core/hle/kernel/k_scheduler.h"
#include "core/hle/kernel/k_server_port.h"
#include "core/hle/kernel/k_server_session.h"
#include "core/hle/kernel/k_thread.h"

namespace Kernel {

KServerPort::KServerPort(KernelCore& kernel) : KSynchronizationObject{kernel} {}
KServerPort::~KServerPort() = default;

void KServerPort::Initialize(KernelCore& kernel, KPort* parent) {
    m_parent = parent;
}

bool KServerPort::IsLight(KernelCore& kernel) const {
    return this->GetParent()->IsLight();
}

void KServerPort::CleanupSessions(KernelCore& kernel) {
    if (this->IsLight(kernel)) {
        ASSERT(m_session_list.empty());
    } else {
        ASSERT(m_light_session_list.empty());
    }

    while (true) {
        KServerSession* session = nullptr;
        {
            KScopedSchedulerLock sl{kernel};
            if (!m_session_list.empty()) {
                session = std::addressof(m_session_list.front());
                m_session_list.pop_front();
            }
        }

        if (session != nullptr) {
            session->Close(kernel);
        } else {
            break;
        }
    }

    while (true) {
        KLightServerSession* session = nullptr;
        {
            KScopedSchedulerLock sl{kernel};
            if (!m_light_session_list.empty()) {
                session = std::addressof(m_light_session_list.front());
                m_light_session_list.pop_front();
            }
        }

        if (session != nullptr) {
            session->Close(kernel);
        } else {
            break;
        }
    }
}

void KServerPort::Destroy(KernelCore& kernel) {
    m_parent->OnServerClosed(kernel);

    this->CleanupSessions(kernel);

    m_parent->Close(kernel);
}

bool KServerPort::IsSignaled(KernelCore& kernel) const {
    if (this->IsLight(kernel)) {
        return !m_light_session_list.empty();
    } else {
        return !m_session_list.empty();
    }
}

void KServerPort::EnqueueSession(KernelCore& kernel, KServerSession* session) {
    ASSERT(!this->IsLight(kernel));

    if (m_host_served.load(std::memory_order_relaxed)) {
        session->SetHostServed();
    }

    KScopedSchedulerLock sl{kernel};

    m_session_list.push_back(*session);
    if (m_session_list.size() == 1) {
        this->NotifyAvailable(kernel);
    }
}

void KServerPort::EnqueueSession(KernelCore& kernel, KLightServerSession* session) {
    ASSERT(this->IsLight(kernel));

    KScopedSchedulerLock sl{kernel};

    m_light_session_list.push_back(*session);
    if (m_light_session_list.size() == 1) {
        this->NotifyAvailable(kernel);
    }
}

KServerSession* KServerPort::AcceptSession(KernelCore& kernel) {
    ASSERT(!this->IsLight(kernel));

    KScopedSchedulerLock sl{kernel};

    if (m_session_list.empty()) {
        return nullptr;
    }

    KServerSession* session = std::addressof(m_session_list.front());
    m_session_list.pop_front();
    return session;
}

KLightServerSession* KServerPort::AcceptLightSession(KernelCore& kernel) {
    ASSERT(this->IsLight(kernel));

    KScopedSchedulerLock sl{kernel};

    if (m_light_session_list.empty()) {
        return nullptr;
    }

    KLightServerSession* session = std::addressof(m_light_session_list.front());
    m_light_session_list.pop_front();
    return session;
}

}
