// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "common/common_types.h"

namespace Core {
class System;
}

namespace Kernel {
class KThread;
}

namespace Core::Det {

extern const bool g_enabled;

extern const bool g_slices_requested;

extern std::atomic<u64> g_exclusive_fails;
extern std::atomic<u64> g_exclusive_fail_addr;

inline void NoteExclusiveResult(bool ok, u64 vaddr) {
    if (!ok && g_enabled) {
        g_exclusive_fails.fetch_add(1, std::memory_order_relaxed);
        g_exclusive_fail_addr.store(vaddr, std::memory_order_relaxed);
    }
}

inline bool Enabled() {
    return g_enabled;
}

void OnSvc(Core::System& system, const Kernel::KThread& thread, u32 imm,
           std::span<const u64, 8> in, std::span<const u64, 8> out);

void NoteIpc(std::string&& text);

void OnIpc(Core::System& system, const Kernel::KThread& requester, std::string_view service,
           u32 command, u32 type, u32 result, std::span<const u32> request,
           std::span<const u32> response, u64 buffers = 0);

void BeginLogRun(bool deterministic);

void OnPresent(Core::System& system);

void OnGpuPublish(Core::System& system, u64 window, std::string_view site, u64 work,
                  std::span<const std::pair<u32, u32>> changed, bool pending);

void OnHostWake(Core::System& system, std::size_t core, const char* from);

void OnHostSchedule(Core::System& system, std::string_view name, s64 at_ns, const char* from);

bool SliceTraceWanted(s64 now_ns);

void OnSlice(Core::System& system, std::size_t core, u64 thread_id, u64 cycles, u64 pc, u64 lr,
             u64 halt, s64 downcount);

void OnSkip(Core::System& system, std::string_view name, s64 to_ns);

void OnSched(Core::System& system, std::string&& text);

void OnHostGpuWindow(Core::System& system, std::string&& text);

}
