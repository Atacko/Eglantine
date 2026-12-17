// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/savestate/savestate.h"

namespace Core::SaveState::ProcessMemory {

inline constexpr u32 Tag = Common::SaveState::MakeTag("PMEM");
inline constexpr u32 Version = 1;

/// Saves every readable, mapped block of the application process (code, data, heap, stacks,
/// TLS, shared and transfer memory), as independently zstd-compressed 1 MiB chunks; all-zero
/// chunks are stored as a flag. Load requires the current process to have the same block
/// layout (same program, same point in its memory history), which P1 does not restore.
Result Save(Core::System& system, Common::SaveState::Archive& ar);
Result Load(Core::System& system, Common::SaveState::Archive& ar, u32 version,
            const LoadContext& ctx);

} // namespace Core::SaveState::ProcessMemory
