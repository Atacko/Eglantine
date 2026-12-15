// SPDX-License-Identifier: GPL-3.0-or-later AND MIT

#pragma once

#include <algorithm>
#include <cstring>
#include <span>

#include "common/common_types.h"

namespace Vulkan::Nvn {

// A transfer still reads earlier scratch bytes. Append disjoint, aligned ranges
// and wait only when wrapping to the beginning. The caller commits the end after
// recording so a failed upload cannot consume the dependency.
struct UntileScratchSlice {
    u64 offset{};
    bool reuse{};
};

[[nodiscard]] constexpr UntileScratchSlice PlanUntileSlice(u64 used, u64 capacity, u64 bytes,
                                                            u64 alignment) {
    const u64 next = (used + alignment - 1) & ~(alignment - 1);
    if (next <= capacity && bytes <= capacity - next) {
        return {next, false};
    }
    return {0, true};
}

struct UntileFlightBudget {
    static constexpr u64 Chunk = u64{32} << 20;
    static constexpr u64 Limit = u64{96} << 20;

    bool large_input{};
    u64 large_output{};

    bool Reserve(u64 input, u64 output) {
        if (input > Limit || output > Limit || (input > Chunk && large_input) ||
            (large_output != 0 && output > large_output)) {
            return false;
        }
        large_input |= input > Chunk;
        if (output > Chunk) {
            large_output = (std::max)(large_output, output);
        }
        return true;
    }
};

struct UntileGuestSpan {
    u64 bytes;

    bool Include(u64 offset, u64 size, u64 alignment) {
        if (offset % alignment != 0 || offset > UntileFlightBudget::Limit ||
            size > UntileFlightBudget::Limit - offset) {
            return false;
        }
        bytes = (std::max)(bytes, offset + size);
        return true;
    }
};

template <typename Mapped>
bool UntileRangeMapped(u64 address, u64 size, Mapped&& mapped) {
    constexpr u64 PageSize = 4096;
    for (u64 offset = 0; offset < size;) {
        if (!mapped(address + offset)) {
            return false;
        }
        offset += PageSize - (address + offset) % PageSize;
    }
    return size != 0 && mapped(address + size - 1);
}

template <typename Read>
bool GatherUntileInput(std::span<u8> destination, size_t guest_size, Read&& read) {
    if (guest_size > destination.size() || !read(destination.data(), guest_size)) {
        return false;
    }
    std::memset(destination.data() + guest_size, 0, destination.size() - guest_size);
    return true;
}

} // namespace Vulkan::Nvn
