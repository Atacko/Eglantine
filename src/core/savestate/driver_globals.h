// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/savestate/savestate.h"

namespace Core::SaveState::DriverGlobals {

inline constexpr u32 Tag = Common::SaveState::MakeTag("DRVG");
inline constexpr u32 Version = 1;

/// Process-wide driver modes that ioctls switched on after boot and that service handlers read
/// while SVCI replays their creation commands: the Switch 2 NvRm flag (nvhost-ctrl-gpu
/// GetCharacteristics sets Devices::g_nx2_driver and Tegra::g_nx2_ampere), and the present count.
/// Applied before SVCI.
Result Save(Core::System& system, Common::SaveState::Archive& ar);
Result Load(Core::System& system, Common::SaveState::Archive& ar, u32 version,
            const LoadContext& ctx);

} // namespace Core::SaveState::DriverGlobals
