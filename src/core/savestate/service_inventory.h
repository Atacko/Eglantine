// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string_view>

#include "core/savestate/savestate.h"

namespace Core::SaveState::ServiceInventory {

inline constexpr u32 Tag = Common::SaveState::MakeTag("SVCI");
inline constexpr u32 Version = 3;

/// Walks the application process's handle table at save time, recording every session-like object
/// (KClientSession, KSession, KServerSession, KLightClientSession, KLightSession,
/// KLightServerSession, KClientPort, KServerPort) with its resolved HLE service/port name, domain
/// flag, live domain object IDs and handler names, creation records (for sub-interfaces,
/// KReadableEvent, and KSharedMemory), shared memory mappings, process-owned KEvent/KReadableEvent
/// pairs, plus counts of all other handle types, and logs a compact per-service summary.
Result Save(Core::System& system, Common::SaveState::Archive& ar);

/// Validates or applies SVCI. On same-boot rewind (ctx.fresh_boot == false), skips the payload
/// without modifying state. On fresh-boot load, Validate verifies all creation records, resource
/// limits, handle slots, and PMAP-deferred Shared blocks; Apply recreates every session, domain
/// object, KSharedMemory mapping/handle, KReadableEvent, and KEvent at its exact saved handle.
Result Load(Core::System& system, Common::SaveState::Archive& ar, u32 version,
            const LoadContext& ctx);

[[nodiscard]] bool HasValidated();
[[nodiscard]] bool HasValidatedHandle(u32 handle, u16 class_token, std::string_view type_name);
[[nodiscard]] bool MayCreateTimingEvent(std::string_view name);
void ClearValidated();

} // namespace Core::SaveState::ServiceInventory
