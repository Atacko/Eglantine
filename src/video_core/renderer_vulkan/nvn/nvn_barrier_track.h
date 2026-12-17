// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later


#pragma once

#include <algorithm>
#include <span>
#include <vector>

#include "common/common_types.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan::Nvn {

inline constexpr u32 BARRIER_MERGE_BUFFERS = 1;
inline constexpr u32 BARRIER_MERGE_INLINE = 2;
inline constexpr u32 BARRIER_MERGE_ADJACENT = 4;

[[nodiscard]] constexpr u32 BarrierMergeMask(u64 mode) {
    switch (mode) {
    case 0:
        return 0;
    case 2:
        return BARRIER_MERGE_BUFFERS;
    case 3:
        return BARRIER_MERGE_INLINE;
    case 4:
        return BARRIER_MERGE_ADJACENT;
    default:
        return BARRIER_MERGE_BUFFERS | BARRIER_MERGE_INLINE | BARRIER_MERGE_ADJACENT;
    }
}

struct BufferAccess {
    VkBuffer buffer{};
    u64 begin{};
    u64 end{};
    bool write{};
};

class BarrierTracker {
public:
    static constexpr size_t MAX_RANGES = 256;

    [[nodiscard]] bool Empty() const noexcept {
        return ranges.empty() && !saturated;
    }

    [[nodiscard]] bool Conflicts(std::span<const BufferAccess> accesses) const noexcept {
        if (saturated) {
            return !accesses.empty();
        }
        for (const BufferAccess& access : accesses) {
            if (access.buffer == VK_NULL_HANDLE || access.end < access.begin) {
                return true;
            }
            if (access.end == access.begin) {
                continue;
            }
            for (const BufferAccess& noted : ranges) {
                if (noted.buffer == access.buffer && noted.begin < access.end &&
                    access.begin < noted.end && (noted.write || access.write)) {
                    return true;
                }
            }
        }
        return false;
    }

    void Note(std::span<const BufferAccess> accesses) {
        for (const BufferAccess& access : accesses) {
            if (access.buffer == VK_NULL_HANDLE || access.end < access.begin) {
                saturated = true;
                continue;
            }
            if (access.end == access.begin) {
                continue;
            }
            Add(access);
        }
    }

    void Clear() noexcept {
        ranges.clear();
        saturated = false;
    }

    [[nodiscard]] size_t Size() const noexcept {
        return ranges.size();
    }
    [[nodiscard]] bool Saturated() const noexcept {
        return saturated;
    }

private:
    void Add(BufferAccess access) {
        if (saturated) {
            return;
        }
        for (BufferAccess& noted : ranges) {
            if (noted.buffer == access.buffer && noted.write == access.write &&
                noted.begin <= access.end && access.begin <= noted.end) {
                noted.begin = (std::min)(noted.begin, access.begin);
                noted.end = (std::max)(noted.end, access.end);
                return;
            }
        }
        if (ranges.size() >= MAX_RANGES) {
            saturated = true;
            return;
        }
        ranges.push_back(access);
    }

    std::vector<BufferAccess> ranges;
    bool saturated{false};
};

}
