// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Whether save states are on for the running game: Settings::values.save_states (or a yuzu-cmd
// save-state env switch), latched once when a game boots (System::Load, before the kernel and the
// services start) and never changed while it runs. Off, every bookkeeping hook save states need
// during normal emulation (nvdrv ioctl journal, service creation records, SVC entry snapshots, the
// GPU memory registry's sparse page records...) returns at once, so emulation behaves as if the
// feature wasn't compiled in. Kept dependency-free so any header can include it.
namespace Core::SaveState {

namespace Detail {
inline bool g_enabled = false;
} // namespace Detail

/// Cheap check for hot paths. Only LatchEnabled writes the value, while no game runs.
[[nodiscard]] inline bool Enabled() noexcept {
    return Detail::g_enabled;
}

/// Reads the setting (and the yuzu-cmd env switches EDEN_NX2_SAVESTATE_LOAD / _REWIND / _TEST /
/// _RETRY, which force save states on for that run) and latches it. Called by System::Load.
void LatchEnabled();

} // namespace Core::SaveState
