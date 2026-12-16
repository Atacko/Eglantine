// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "common/common_types.h"

/// Program IDs of the games the emulator has title-specific behaviour for. Every comparison
/// against a known title uses one of these, so an ID and the game it belongs to are written once.
namespace Common::GameIds {

// Nintendo Switch
inline constexpr u64 NinjaGaidenRageboundProgramId = 0x0100781020710000ULL;

// Nintendo Switch 2
inline constexpr u64 MarioKartWorldProgramId = 0x0400C3F00006E000ULL;
inline constexpr u64 OcarinaOfTimeProgramId = 0x0400486024DEC000ULL;
inline constexpr u64 HyruleWarriorsProgramId = 0x04003F40232DE000ULL;
inline constexpr u64 DonkeyKongBananzaProgramId = 0x040074A01BF12000ULL;
inline constexpr u64 SplatoonRaidersProgramId = 0x0400380020056000ULL;
inline constexpr u64 YoshiProgramId = 0x0400245021D2C000ULL;
inline constexpr u64 KirbyAirRidersProgramId = 0x040077201BE50000ULL;
inline constexpr u64 StarFoxProgramId = 0x0400E88025B1A000ULL;
inline constexpr u64 SwitchSportsResortProgramId = 0x0400000000000849ULL;
inline constexpr u64 XenobladeChronicles2ProgramId = 0x0400E95004038001ULL;
inline constexpr u64 XenobladeChronicles3ProgramId = 0x040074F013262001ULL;
/// The only title that keeps the per-entry DMA writer wait: it read its instanced draws' culling
/// arguments again after the GPU had written them (see dma_pusher.cpp).
inline constexpr u64 CullingArgumentsProgramId = 0x040041E0212AE000ULL;

} // namespace Common::GameIds
