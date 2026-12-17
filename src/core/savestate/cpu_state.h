// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/hle/kernel/svc_types.h"
#include "core/savestate/savestate.h"

namespace Core::SaveState::CpuState {

inline constexpr u32 Tag = Common::SaveState::MakeTag("CPUS");
inline constexpr u32 Version = 1;

/// Saves the architectural CPU context (Svc::ThreadContext including TPIDR_EL0, plus
/// TPIDRRO_EL0/TLS address) of every guest thread in the application process, keyed by
/// thread id.
Result Save(Core::System& system, Common::SaveState::Archive& ar);

/// Validates the saved CPU records without requiring live thread-set equality (KernelState
/// reconciles the thread set), then in Apply restores contexts for existing threads, stashes
/// contexts for threads KernelState will recreate/replace, and clears per-core JIT caches and
/// exclusive monitors.
Result Load(Core::System& system, Common::SaveState::Archive& ar, u32 version,
            const LoadContext& ctx);

/// Returns whether Validate recorded a saved CPU context for `thread_id`.
[[nodiscard]] bool HasValidatedThreads();
[[nodiscard]] bool HasValidatedThread(u64 thread_id);

/// Consumes a saved CPU context stashed during Apply for a thread recreated by KernelState.
[[nodiscard]] bool TakeSavedThreadContext(u64 thread_id, Kernel::Svc::ThreadContext& out_context);
void ClearSavedThreadContexts();

} // namespace Core::SaveState::CpuState
