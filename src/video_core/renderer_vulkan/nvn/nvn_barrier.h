// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later


#pragma once

#include "common/common_types.h"

namespace Vulkan::Nvn {

inline constexpr u32 NVN_BARRIER_ORDER_PRIMITIVES = 0x1;
inline constexpr u32 NVN_BARRIER_ORDER_FRAGMENTS = 0x2;
inline constexpr u32 NVN_BARRIER_ORDER_FRAGMENTS_TILED = 0x4;
inline constexpr u32 NVN_BARRIER_ORDER_INDIRECT_DATA = 0x8;
inline constexpr u32 NVN_BARRIER_PRIVATE_INDIRECT = 0x400;

[[nodiscard]] constexpr bool NvnBarrierOrdersAllWork(u32 bits) {
    return (bits & (NVN_BARRIER_ORDER_PRIMITIVES | NVN_BARRIER_ORDER_INDIRECT_DATA |
                    NVN_BARRIER_PRIVATE_INDIRECT)) != 0;
}

[[nodiscard]] constexpr bool NvnBarrierOrders(u32 bits) {
    return NvnBarrierOrdersAllWork(bits) ||
           (bits & (NVN_BARRIER_ORDER_FRAGMENTS | NVN_BARRIER_ORDER_FRAGMENTS_TILED)) != 0;
}

}
