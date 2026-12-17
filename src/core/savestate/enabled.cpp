// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <array>
#include <cstdlib>
#include <string_view>

#include "common/logging.h"
#include "common/settings.h"
#include "core/savestate/enabled.h"

namespace Core::SaveState {

void LatchEnabled() {
    bool enabled = Settings::values.save_states.GetValue();
    std::string_view forced_by;
    if (!enabled) {
        // yuzu-cmd's save/load switches turn save states on for that run, so test harnesses work
        // without a config change.
        static constexpr std::array switches{
            "EDEN_NX2_SAVESTATE_LOAD",
            "EDEN_NX2_SAVESTATE_REWIND",
            "EDEN_NX2_SAVESTATE_TEST",
            "EDEN_NX2_SAVESTATE_RETRY",
        };
        for (const char* name : switches) {
            if (const char* value = std::getenv(name); value != nullptr && value[0] != '\0') {
                enabled = true;
                forced_by = name;
                break;
            }
        }
    }
    Detail::g_enabled = enabled;
    if (!forced_by.empty()) {
        LOG_INFO(Core, "Save states: enabled for this run by {}", forced_by);
    } else {
        LOG_INFO(Core, "Save states: {}", enabled ? "enabled" : "disabled");
    }
}

} // namespace Core::SaveState
