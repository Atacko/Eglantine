// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2024 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/scope_exit.h"

#include "core/hle/kernel/k_process.h"
#include "core/hle/kernel/svc_types.h"
#include "core/hle/service/os/process.h"
#include "core/loader/loader.h"

namespace Service {

bool Process::Initialize(Loader::AppLoader& loader, Loader::ResultStatus& out_load_result) {
    this->Finalize();

    auto* const process = Kernel::KProcess::Create(m_system.Kernel());
    Kernel::KProcess::Register(m_system.Kernel(), process);

    SCOPE_EXIT {
        process->Close(m_system.Kernel());
    };

    const auto [load_result, load_parameters] = loader.Load(*process, m_system);
    out_load_result = load_result;

    if (load_result != Loader::ResultStatus::Success) {
        return false;
    }

    m_system.Kernel().AppendNewProcess(process);

    m_main_thread_priority = load_parameters->main_thread_priority;
    m_main_thread_stack_size = load_parameters->main_thread_stack_size;

    m_process_started = false;

    m_process = process;
    m_process->Open(m_system.Kernel());

    return true;
}

void Process::Finalize() {
    this->Terminate();

    if (m_process) {
        m_process->Close(m_system.Kernel());
        m_system.Kernel().RemoveProcess(m_process);
    }

    m_process = nullptr;
    m_main_thread_priority = 0;
    m_main_thread_stack_size = 0;
    m_process_started = false;
}

bool Process::Run() {
    if (m_process_started) {
        return false;
    }

    if (m_process) {
        m_process->Run(m_system.Kernel(), m_main_thread_priority, m_main_thread_stack_size);
    }

    m_process_started = true;

    return true;
}

void Process::Terminate() {
    if (m_process) {
        m_process->Terminate(m_system.Kernel());
    }
}

void Process::ResetSignal() {
    if (m_process) {
        m_process->Reset(m_system.Kernel());
    }
}

bool Process::IsRunning() const {
    if (m_process) {
        const auto state = m_process->GetState();
        return state == Kernel::KProcess::State::Running ||
               state == Kernel::KProcess::State::RunningAttached ||
               state == Kernel::KProcess::State::DebugBreak;
    }

    return false;
}

bool Process::IsTerminated() const {
    if (m_process) {
        return m_process->IsTerminated();
    }

    return false;
}

u64 Process::GetProcessId() const {
    if (m_process) {
        return m_process->GetProcessId();
    }

    return 0;
}

u64 Process::GetProgramId() const {
    if (m_process) {
        return m_process->GetProgramId();
    }

    return 0;
}

void Process::Suspend(bool suspended) {
    if (m_process) {
        m_process->SetActivity(m_system.Kernel(), suspended ? Kernel::Svc::ProcessActivity::Paused : Kernel::Svc::ProcessActivity::Runnable);
    }
}

}
