// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <span>
#include <string>
#include <vector>

#include "common/common_types.h"

namespace Core {
class System;
}

namespace Tegra::Control {
struct ChannelState;
}

namespace Tegra::SaveState {

inline constexpr u32 ChannelVersion = 4;
inline constexpr u32 ChannelMinVersion = 3;
inline constexpr u32 MacroVersion = 1;

inline std::atomic<bool> g_snapshot_reads{false};

[[nodiscard]] bool IsChannelIdle(Control::ChannelState& channel, std::string& why);

[[nodiscard]] bool CaptureChannel(Core::System& system, Control::ChannelState& channel,
                                  std::vector<u8>& out, std::string& error);
[[nodiscard]] bool ValidateChannel(std::span<const u8> data, std::string& error);
[[nodiscard]] bool RestoreChannel(Control::ChannelState& channel, std::span<const u8> data,
                                  std::string& error);

[[nodiscard]] bool CaptureMacros(Control::ChannelState& channel, std::vector<u8>& out,
                                 std::string& error);
[[nodiscard]] bool ValidateMacros(std::span<const u8> data, std::string& error);
[[nodiscard]] bool RestoreMacros(Control::ChannelState& channel, std::span<const u8> data,
                                 std::string& error);

}
