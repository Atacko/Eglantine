// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2024 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <utility>

#include "core/hle/kernel/k_process.h"
#include "core/hle/service/am/process_holder.h"

namespace Service::AM {

ProcessHolder::ProcessHolder(Kernel::KernelCore& kernel, std::shared_ptr<Applet> applet,
                             Kernel::KProcess* process)
    : MultiWaitHolder(process), m_applet(std::move(applet)), m_process_handle(kernel, process) {}

ProcessHolder::~ProcessHolder() {
    this->UnlinkFromMultiWait();
}

}
