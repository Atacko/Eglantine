// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/savestate/savestate.h"

namespace Core::SaveState::KernelState {

inline constexpr u32 Tag = Common::SaveState::MakeTag("KRNL");
inline constexpr u32 Version = 4;

Result Save(Core::System& system, Common::SaveState::Archive& ar);

u64 FindThreadNotReadyToSave(Core::System& system);

void LogGuestThreads(Core::System& system);

Result Load(Core::System& system, Common::SaveState::Archive& ar, u32 version,
            const LoadContext& ctx);

}
