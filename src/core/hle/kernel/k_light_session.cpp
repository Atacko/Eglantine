// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "core/hle/kernel/k_client_port.h"
#include "core/hle/kernel/k_light_client_session.h"
#include "core/hle/kernel/k_light_server_session.h"
#include "core/hle/kernel/k_light_session.h"
#include "core/hle/kernel/k_process.h"

namespace Kernel {

KLightSession::KLightSession(KernelCore& kernel)
    : KAutoObjectWithSlabHeapAndContainer(kernel)
    , m_server(kernel)
    , m_client(kernel)
{}
KLightSession::~KLightSession() = default;

void KLightSession::Initialize(KernelCore& kernel, KClientPort* client_port, uintptr_t name) {
    this->Open(kernel);

    KAutoObject::Create(std::addressof(m_server));
    KAutoObject::Create(std::addressof(m_client));

    m_server.Initialize(this);
    m_client.Initialize(this);

    m_state = State::Normal;
    m_name = name;

    m_process = GetCurrentProcessPointer(kernel);
    m_process->Open(kernel);

    m_port = client_port;
    if (m_port != nullptr) {
        m_port->Open(kernel);
    }

    m_initialized = true;
}

void KLightSession::Finalize(KernelCore& kernel) {
    if (m_port != nullptr) {
        m_port->OnSessionFinalized(kernel);
        m_port->Close(kernel);
    }
}

void KLightSession::OnServerClosed(KernelCore& kernel) {
    if (m_state == State::Normal) {
        m_state = State::ServerClosed;
        m_client.OnServerClosed(kernel);
    }
    this->Close(kernel);
}

void KLightSession::OnClientClosed(KernelCore& kernel) {
    if (m_state == State::Normal) {
        m_state = State::ClientClosed;
        m_server.OnClientClosed(kernel);
    }
    this->Close(kernel);
}

void KLightSession::PostDestroy(KernelCore& kernel, uintptr_t arg) {
    KProcess* owner = reinterpret_cast<KProcess*>(arg);
    owner->ReleaseResource(kernel, Svc::LimitableResource::SessionCountMax, 1);
    owner->Close(kernel);
}

}
