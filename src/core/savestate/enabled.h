// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

namespace Core::SaveState {

namespace Detail {
inline bool g_enabled = false;
}

[[nodiscard]] inline bool Enabled() noexcept {
    return Detail::g_enabled;
}

void LatchEnabled();

}
