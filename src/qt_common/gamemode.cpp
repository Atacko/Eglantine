// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#ifdef __unix__
#include <gamemode_client.h>
#endif
#include "common/logging.h"
#include "qt_common/config/uisettings.h"
#include "qt_common/gamemode.h"

namespace Common::FeralGamemode {

void Start() noexcept {
    if (UISettings::values.enable_gamemode) {
#ifdef __unix__
        if (gamemode_request_start() < 0) {
#ifdef __linux__
            LOG_WARNING(Frontend, "{}", gamemode_error_string());
#else
            LOG_INFO(Frontend, "{}", gamemode_error_string());
#endif
        } else {
            LOG_INFO(Frontend, "Done");
        }
#endif
    }
}

void Stop() noexcept {
    if (UISettings::values.enable_gamemode) {
#ifdef __unix__
        if (gamemode_request_end() < 0) {
#ifdef __linux__
            LOG_WARNING(Frontend, "{}", gamemode_error_string());
#else
            LOG_INFO(Frontend, "{}", gamemode_error_string());
#endif
        } else {
            LOG_INFO(Frontend, "Done");
        }
#endif
    }
}

}
