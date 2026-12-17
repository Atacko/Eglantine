// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdlib>
#include <cstring>

namespace Shader::Backend::SPIRV {

inline bool SsboAlignFixEnabled() {
    static const bool enabled = [] {
        const char* value = std::getenv("EGLANTINE_SSBO_ALIGN_FIX");
        return value == nullptr || std::strcmp(value, "0") != 0;
    }();
    return enabled;
}

}
