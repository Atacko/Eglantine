// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <string>
#include <vector>

#include "common/common_types.h"

namespace Kernel {
class KThread;
}

namespace Service {

struct UnimplementedCommandRecord {
    std::string service;
    u32 command{};
    std::string function;
    u64 count{};
    bool auto_stubbed{};
    u64 first_seen_us{};
    std::string first_request;
    std::string first_backtrace;
};

void RecordUnimplementedCommand(const std::string& service, u32 command,
                                const std::string& function, bool auto_stubbed,
                                const std::string& request_words, const Kernel::KThread* caller);

using UnimplementedHook = void (*)(const UnimplementedCommandRecord&);
inline std::atomic<UnimplementedHook> g_unimplemented_hook{nullptr};

std::vector<UnimplementedCommandRecord> GetUnimplementedCommands();
void ClearUnimplementedCommands();

}
