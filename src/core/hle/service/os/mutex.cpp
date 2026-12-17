// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "core/core.h"
#include "core/hle/kernel/k_event.h"
#include "core/hle/kernel/k_synchronization_object.h"
#include "core/hle/service/os/mutex.h"

namespace Service {

Mutex::Mutex(Core::System& system) : m_system(system) {
    m_event = Kernel::KEvent::Create(system.Kernel());
    m_event->Initialize(system.Kernel(), nullptr);

    Kernel::KEvent::Register(system.Kernel(), m_event);

    ASSERT(R_SUCCEEDED(m_event->Signal(system.Kernel())));
}

Mutex::~Mutex() {
    m_event->GetReadableEvent().Close(m_system.Kernel());
    m_event->Close(m_system.Kernel());
}

void Mutex::lock() {
    while (R_FAILED(m_event->GetReadableEvent().Reset(m_system.Kernel()))) {
        s32 index;
        Kernel::KSynchronizationObject* obj = &m_event->GetReadableEvent();

        ASSERT(R_SUCCEEDED(
            Kernel::KSynchronizationObject::Wait(m_system.Kernel(), &index, &obj, 1, -1)));
    }

}

void Mutex::unlock() {
    ASSERT(R_SUCCEEDED(m_event->Signal(m_system.Kernel())));
}

}
