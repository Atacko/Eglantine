// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <functional>
#include <span>
#include <vector>

#include "common/common_types.h"

namespace Kernel {
class KThread;
struct DebugWatchpoint;
}

namespace Core {

enum class DebuggerAction {
    Interrupt,
    Continue,
    ContinueThreads,
    StepThread,
    ShutdownEmulation,
};

class DebuggerBackend {
public:
    virtual ~DebuggerBackend() = default;

    virtual std::span<const u8> ReadFromClient() = 0;

    virtual void WriteToClient(std::span<const u8> data) = 0;

    virtual Kernel::KThread* GetActiveThread() = 0;

    virtual void SetActiveThread(Kernel::KThread* thread) = 0;
};

class DebuggerFrontend {
public:
    explicit DebuggerFrontend(DebuggerBackend& backend_) : backend{backend_} {}

    virtual ~DebuggerFrontend() = default;

    virtual void Connected() = 0;

    virtual void Stopped(Kernel::KThread* thread) = 0;

    virtual void ShuttingDown() = 0;

    virtual void Watchpoint(Kernel::KThread* thread, const Kernel::DebugWatchpoint& watch) = 0;

    [[nodiscard]] virtual std::vector<DebuggerAction> ClientData(std::span<const u8> data) = 0;

protected:
    DebuggerBackend& backend;
};

}
