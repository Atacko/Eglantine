// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "common/common_types.h"

namespace VideoCore {

enum class GameDlssState : u8 {
    None,
    Checking,
    Network,
    Replacement,
};

enum class GameDlssReason : u8 {
    None,
    TurnedOff,
    NvidiaDlss,
    ResolutionScaling,
    Unsupported,
    PassesCannotRun,
    InvalidOutput,
    OutputMismatch,
};

struct GameDlssStatus {
    GameDlssState state{};
    GameDlssReason reason{};
    u32 rejected_passes{};
};

[[nodiscard]] const char* GameDlssReasonText(GameDlssReason reason);

struct GameDlssProbe {
    u32 blocks{};
    u32 mismatched{};
    u32 invalid_samples{};
    f32 worst{};
};

}
