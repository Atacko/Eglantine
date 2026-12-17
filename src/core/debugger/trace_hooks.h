// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once


#include <array>
#include <atomic>
#include <span>
#include <string_view>

#include "common/common_types.h"

namespace Kernel {
class KThread;
}

namespace Core::Trace {

struct IpcCall {
    std::string_view service;
    std::string_view function;
    u32 command;
    u32 type;
    u32 result;
    u64 thread_id;
    std::span<const u32> request;
};

struct SvcCall {
    u32 imm;
    u64 thread_id;
    std::array<u64, 4> in;
    std::array<u64, 3> out;
};

using IpcHook = void (*)(const IpcCall&);
using SvcHook = void (*)(const SvcCall&);
using CrashHook = void (*)(std::string_view kind, std::string_view detail,
                           const Kernel::KThread* thread);

inline std::atomic<IpcHook> g_ipc_hook{nullptr};
inline std::atomic<SvcHook> g_svc_hook{nullptr};
inline std::atomic<CrashHook> g_crash_hook{nullptr};

inline void NotifyCrash(std::string_view kind, std::string_view detail,
                        const Kernel::KThread* thread) {
    if (const auto hook = g_crash_hook.load(std::memory_order_acquire)) {
        hook(kind, detail, thread);
    }
}

}
