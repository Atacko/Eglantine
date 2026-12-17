// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/savestate/savestate.h"

namespace Core::SaveState::GpuState {

inline constexpr u32 Tag = Common::SaveState::MakeTag("GPUS");
inline constexpr u32 Version = 2; ///< 2: sparse regions and their blocks/tiles

/// GPU-side state: the Switch 2 GPU mappings (Nx2GpuMemoryRegistry), the nvdrv ioctl journal
/// (address spaces, channels, nvmap handles), and each channel's engine state plus the shared
/// macro RAM. Saving drains the GPU first and is refused if it doesn't get idle.
Result Save(Core::System& system, Common::SaveState::Archive& ar);

/// Runs before any section is saved: waits until the GPU has executed everything queued (the
/// guest is paused, but the GPU thread still works through what it was given). Saved after it,
/// guest memory holds every semaphore release and write the saved channel positions are past;
/// saved before it, a release could land after PMEM read memory and be lost (MKW deadlocked on
/// a semaphore one short of the value the channel waited for).
Result DrainBeforeSave(Core::System& system);

/// Fresh boot only. Apply runs after SVCI (the device fds are open again) and SVST (syncpoints
/// restored): mappings first, then the journal replay through the real ioctl handlers, then the
/// channels are initialized and their engine state written.
Result Load(Core::System& system, Common::SaveState::Archive& ar, u32 version,
            const LoadContext& ctx);

} // namespace Core::SaveState::GpuState
