// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2024 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <memory>

#include "core/hle/kernel/k_auto_object.h"
#include "core/hle/service/os/multi_wait_holder.h"

namespace Kernel {
class KProcess;
}

namespace Service::AM {

struct Applet;

class ProcessHolder : public MultiWaitHolder, public Common::IntrusiveListBaseNode<ProcessHolder> {
public:
    ProcessHolder(Kernel::KernelCore& kernel, std::shared_ptr<Applet> applet,
                  Kernel::KProcess* process);
    ~ProcessHolder();

    const std::shared_ptr<Applet>& GetApplet() const {
        return m_applet;
    }

private:
    std::shared_ptr<Applet> m_applet;
    Kernel::KScopedAutoObject<Kernel::KProcess> m_process_handle;
};

}
