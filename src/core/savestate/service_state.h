// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string_view>

#include "core/savestate/savestate.h"

namespace Core::SaveState::ServiceState {

inline constexpr u32 Tag = Common::SaveState::MakeTag("SVST");
inline constexpr u32 Version = 2;

/// Per-service C++ state that SVCI's session recreation doesn't re-derive: the Host1x guest and
/// host syncpoint values, the nvdrv syncpoint allocation table, and kind-tagged blobs written by
/// SessionRequestHandler::CaptureSaveState for each live session handler / domain object.
Result Save(Core::System& system, Common::SaveState::Archive& ar);

/// Fresh-boot load only (a same-boot rewind skips the payload: syncpoint values can't go back).
/// Validate decodes every blob and checks it belongs to a session SVCI will recreate; Apply runs
/// after SVCI (sessions exist) and PMEM (guest memory written), before CTIM.
Result Load(Core::System& system, Common::SaveState::Archive& ar, u32 version,
            const LoadContext& ctx);

/// True if a validated blob will create a CoreTiming event of this name in Apply.
[[nodiscard]] bool MayCreateTimingEvent(std::string_view name);
void ClearValidated();

} // namespace Core::SaveState::ServiceState
