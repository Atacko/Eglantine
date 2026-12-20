// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later


#pragma once

#include <array>
#include <string>
#include <string_view>

#include "common/common_types.h"

namespace Vulkan::Nvn {

enum class VtxCov : u8 {
    Staged,
    Mirror,
    MirrorBind,
    Device,
    StageOff,
    ShaderWrites,
    TooLarge,
    TotalCap,
    NotScannedTargets,
    NotScannedCall,
    NotScannedEnd,
    NotScanned,
    IndexIndirect,
    Pending,
    Shadowed,
    FewDraws,
    NoMirrorSize,
    NoMirrorBudget,
    NoMirrorAlign,
    NoMirrorRefused,
    NoDeviceMemory,
    CopyBound,
    MirrorStale,
    RawWrites,
    Dropped,
    SizeShort,
    Other,
    Count,
};

inline constexpr size_t VTXCOV_REASONS = static_cast<size_t>(VtxCov::Count);

inline constexpr std::array<std::string_view, VTXCOV_REASONS> VTXCOV_NAMES{
    "staged",          "mirror",         "mirror_bind",      "device",
    "stage_off",       "shader_writes",  "too_large",        "total_cap",
    "not_scanned_rt",  "not_scanned_call", "not_scanned_end", "not_scanned",
    "index_indirect",  "pending",        "shadowed",         "few_draws",
    "no_mirror_size",  "no_mirror_budget", "no_mirror_align", "no_mirror_refused",
    "no_device_memory", "copy_bound",    "mirror_stale",     "raw_writes",
    "dropped",         "size_short",     "other",
};
static_assert(VTXCOV_NAMES.back() == "other");

[[nodiscard]] constexpr bool VtxCovServed(VtxCov reason) noexcept {
    return reason <= VtxCov::Device;
}

enum VtxCovSwitch : u32 {
    VTXCOV_INPASS = 1u << 0,
    VTXCOV_SHADER_WRITES = 1u << 1,
    VTXCOV_BOUND = 1u << 2,
    VTXCOV_BIGPOOL = 1u << 3,
    VTXCOV_ALL = VTXCOV_INPASS | VTXCOV_SHADER_WRITES | VTXCOV_BOUND | VTXCOV_BIGPOOL,
};

inline constexpr u64 VTXCOV_COPY_BYTES = u64{32} << 20;

inline constexpr u64 VTXCOV_BIND_MAX_BYTES = u64{16} << 20;

[[nodiscard]] std::string VtxCovSwitchNames(u32 switches);

struct VtxCovCounts {
    std::array<std::array<u64, VTXCOV_REASONS>, 2> binds{};
    std::array<std::array<u64, VTXCOV_REASONS>, 2> bytes{};
};

[[nodiscard]] std::string FormatVtxCov(const VtxCovCounts& counts, u64 presents, u64 copy_in_bytes,
                                       u64 staged_bytes, u32 switches);

}
