// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/savestate/savestate.h"

namespace Core::SaveState::KernelState {

inline constexpr u32 Tag = Common::SaveState::MakeTag("KRNL");
inline constexpr u32 Version = 3;

/// Saves the application process's kernel state for same-boot rewind: the handle table
/// (handle value, TypeObj class token/name, object identity, and thread id for thread handles),
/// the global hardware timer tick at save time, the process local region (PLR), and every
/// KThread in KProcess's thread list (thread id, type, stack top, argument, handle values, state,
/// priority/base priority, core/affinity mask, suspend flags, TLS address and 0x200-byte TLS
/// region contents, wait classification and deadline, and SVC entry snapshot).
Result Save(Core::System& system, Common::SaveState::Archive& ar);

/// A thread that was signalled out of WaitProcessWideKeyAtomic and is being handed its mutex
/// can't be saved (see ClassifyWait). Returns its id, or 0 if there is none. Paused system only.
u64 FindThreadInMutexHandoff(Core::System& system);

/// Diagnostic: logs every guest thread's state, PC/LR/SP and wait (call while paused).
void LogGuestThreads(Core::System& system);

/// Validates handle table and thread compatibility (refusing missing non-thread objects with
/// type and handle, and refusing unsupported waits/transitions) without mutating state. In
/// Apply (after CpuState), terminates and removes post-save extra threads, closes post-save
/// extra handles, recreates missing threads (with exact thread id, TLS address/contents, CPU
/// context from CpuState, and handle values), and restores surviving threads' scheduling/wait
/// state.
Result Load(Core::System& system, Common::SaveState::Archive& ar, u32 version,
            const LoadContext& ctx);

} // namespace Core::SaveState::KernelState
