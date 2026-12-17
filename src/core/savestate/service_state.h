// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string_view>

#include "core/savestate/savestate.h"

namespace Core::SaveState::ServiceState {

inline constexpr u32 Tag = Common::SaveState::MakeTag("SVST");
inline constexpr u32 Version = 2;

Result Save(Core::System& system, Common::SaveState::Archive& ar);

Result Load(Core::System& system, Common::SaveState::Archive& ar, u32 version,
            const LoadContext& ctx);

[[nodiscard]] bool MayCreateTimingEvent(std::string_view name);
void ClearValidated();

}
