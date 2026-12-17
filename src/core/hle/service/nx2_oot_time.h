// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <chrono>

#include "common/common_types.h"

namespace Service::Nx2OotTime {

inline constexpr u64 DeltaOffset = 0x3C461E0;
inline constexpr u64 LoadDeltaOffset = 0x3C461E4;
inline constexpr u64 ReturnOffset = 0x3C461E8;
inline constexpr u64 HookOffset = 0x6E6CC4;
inline constexpr u32 HookInstruction = 0x14D57D48;

class FrameDelta {
public:
    using Clock = std::chrono::steady_clock;

    [[nodiscard]] float Update(Clock::time_point now) {
        if (last != Clock::time_point{}) {
            const float seconds = std::chrono::duration<float>(now - last).count();
            last = now;
            if (seconds > StallSeconds) {
                return delta;
            }
            average_seconds += (seconds - average_seconds) * Smoothing;
        }
        last = now;
        const float measured = std::clamp(average_seconds * 60.0f, 1.0f, MaxDelta);
        delta = measured < SnapBelow ? 1.0f : measured;
        return delta;
    }

private:
    static constexpr float StallSeconds = 2.0f;
    static constexpr float Smoothing = 0.125f;
    static constexpr float MaxDelta = 30.0f;
    static constexpr float SnapBelow = 1.1f;

    Clock::time_point last{};
    float average_seconds = 1.0f / 60.0f;
    float delta = 1.0f;
};

}
