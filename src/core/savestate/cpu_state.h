// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/hle/kernel/svc_types.h"
#include "core/savestate/savestate.h"

namespace Core::SaveState::CpuState {

inline constexpr u32 Tag = Common::SaveState::MakeTag("CPUS");
inline constexpr u32 Version = 1;

Result Save(Core::System& system, Common::SaveState::Archive& ar);

Result Load(Core::System& system, Common::SaveState::Archive& ar, u32 version,
            const LoadContext& ctx);

[[nodiscard]] bool HasValidatedThreads();
[[nodiscard]] bool HasValidatedThread(u64 thread_id);

[[nodiscard]] bool TakeSavedThreadContext(u64 thread_id, Kernel::Svc::ThreadContext& out_context);
void ClearSavedThreadContexts();

}
