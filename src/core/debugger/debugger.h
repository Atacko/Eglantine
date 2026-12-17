// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <memory>

#include "common/common_types.h"

namespace Kernel {
class KThread;
struct DebugWatchpoint;
}

namespace Core {
class System;

class DebuggerImpl;

class Debugger {
public:
    explicit Debugger(Core::System& system, u16 server_port);
    ~Debugger();

    bool NotifyThreadStopped(Kernel::KThread* thread);

    void NotifyShutdown();

    bool NotifyThreadWatchpoint(Kernel::KThread* thread, const Kernel::DebugWatchpoint& watch);

private:
    std::unique_ptr<DebuggerImpl> impl;
};
}
