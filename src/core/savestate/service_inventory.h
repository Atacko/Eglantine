// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "core/savestate/savestate.h"

namespace Core::SaveState::ServiceInventory {

inline constexpr u32 Tag = Common::SaveState::MakeTag("SVCI");
inline constexpr u32 Version = 3;

Result Save(Core::System& system, Common::SaveState::Archive& ar);

Result Load(Core::System& system, Common::SaveState::Archive& ar, u32 version,
            const LoadContext& ctx);

[[nodiscard]] bool HasValidated();
[[nodiscard]] bool HasValidatedHandle(u32 handle, u16 class_token, std::string_view type_name);
[[nodiscard]] bool HasValidatedSessionObject(u32 handle, u32 object_id,
                                             std::string_view handler_name);
[[nodiscard]] u32 MayCreateTimingEventCount(std::string_view name);
void ClearValidated();
[[nodiscard]] bool EncodedCommandMatches(std::span<const u32> cmd_buf, u32 command_id, bool is_tipc,
                                         bool is_domain_request);
[[nodiscard]] std::optional<std::vector<u8>> EncodedCmifArgumentBytes(std::span<const u32> cmd_buf,
                                                                      bool is_domain_request,
                                                                      std::size_t byte_offset,
                                                                      std::size_t byte_count);
[[nodiscard]] std::optional<u64> EncodedCmifArgumentU64(std::span<const u32> cmd_buf,
                                                        bool is_domain_request,
                                                        std::size_t byte_offset);

}
