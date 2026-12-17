// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#ifdef __ANDROID__

#include <string>

namespace GPU::Logging::Freedreno {

class FreedrenoDebugger {
public:
    static void Initialize();

    static void SetTUDebugFlags(const std::string& flags);

    static void EnableCommandStreamDump(bool frames_only = false);

    static std::string GetBreadcrumbs();

private:
    static bool is_initialized;
};

}

#endif
