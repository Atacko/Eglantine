// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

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

// Save states: a GPU channel's engine state as raw data (register files, puller and subchannel
// bindings, the macro RAM). Capture runs on the GPU thread while the channel is idle; restore
// writes into a freshly initialized channel and marks every 3D register dirty, so the renderer
// rebuilds pipelines and bindings from them.
namespace Tegra::SaveState {

inline constexpr u32 ChannelVersion = 1;
inline constexpr u32 MacroVersion = 1;

/// Whether the channel has nothing queued, suspended or half-parsed. `why` says what is pending.
[[nodiscard]] bool IsChannelIdle(Control::ChannelState& channel, std::string& why);

[[nodiscard]] bool CaptureChannel(Core::System& system, Control::ChannelState& channel,
                                  std::vector<u8>& out, std::string& error);
[[nodiscard]] bool RestoreChannel(Control::ChannelState& channel, std::span<const u8> data,
                                  std::string& error);

/// The Switch 2 macro RAM and bindings the process's channels share, reached through any
/// initialized channel.
[[nodiscard]] bool CaptureMacros(Control::ChannelState& channel, std::vector<u8>& out,
                                 std::string& error);
[[nodiscard]] bool RestoreMacros(Control::ChannelState& channel, std::span<const u8> data,
                                 std::string& error);

} // namespace Tegra::SaveState
