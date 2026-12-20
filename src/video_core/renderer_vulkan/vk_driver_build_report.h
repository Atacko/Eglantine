// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <chrono>

namespace Vulkan::DriverBuildReport {

enum class Kind { Graphics, Compute };

void Record(Kind kind, std::chrono::steady_clock::duration time);

class PrecacheScope {
public:
    PrecacheScope();
    ~PrecacheScope();
    PrecacheScope(const PrecacheScope&) = delete;
    PrecacheScope& operator=(const PrecacheScope&) = delete;
};

void LogSummary(const char* when);

}
