// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/savestate/savestate.h"

namespace Core::SaveState::CoreTimingState {

inline constexpr u32 Tag = Common::SaveState::MakeTag("CTIM");
inline constexpr u32 Version = 2;

/// Saves the CoreTiming clock counters (cpu_ticks, downcount, global_timer, fifo id,
/// pause_end_time) and all pending events identified by EventType name, absolute time, fifo order,
/// and looping interval.
Result Save(Core::System& system, Common::SaveState::Archive& ar);

/// Validates that all serialized event types are registered, then clears the queue and
/// re-schedules every event alongside the saved clock counters in the Apply phase.
Result Load(Core::System& system, Common::SaveState::Archive& ar, u32 version,
            const LoadContext& ctx);

/// Host clock reading (ns) right after the last Apply set the clock to the saved time, or 0;
/// clears it. The rest of the load runs after that and is held off the guest clock.
s64 TakeClockAppliedAtNs();

} // namespace Core::SaveState::CoreTimingState
