// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "common/common_types.h"

namespace Shader::RawCoverage {

inline constexpr u32 TABLE_RING_WORD{2};

inline constexpr u32 BANK_RING_OFFSET{0xF10};

inline constexpr u32 RING_HEADER_BYTES{32};
inline constexpr u32 RING_COUNTER_WORD{0};
inline constexpr u32 RING_PRESENT_WORD{1};
inline constexpr u32 RING_NULL_WORD{2};
inline constexpr u32 RING_ENTRIES{4096};

inline constexpr u32 NULL_ADDRESS_LIMIT{4096};
inline constexpr u32 NULL_RECORDS{256};

inline constexpr u32 RECORD_BYTES{32};
inline constexpr u32 RECORD_KIND_WORD{4};
inline constexpr u32 RECORD_PRESENT_WORD{5};
inline constexpr u32 RECORD_STAGE_SHIFT{8};

enum class Op : u32 {
    Load32 = 1,
    Load64 = 2,
    Load128 = 3,
    Store32 = 4,
    Store64 = 5,
    Store128 = 6,
    StoreSubword = 7,
    Atomic = 8,
};

}
