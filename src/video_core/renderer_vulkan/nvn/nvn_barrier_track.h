// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later


#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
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
            for (auto i = buckets[Bucket(access.buffer)].first; i != 0; i = next[i - 1]) {
                const BufferAccess& noted = ranges[i - 1];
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
        if (!ranges.empty()) {
            buckets.fill({});
            ranges.clear();
        }
        saturated = false;
    }

    [[nodiscard]] size_t Size() const noexcept {
        return ranges.size();
    }
    [[nodiscard]] bool Saturated() const noexcept {
        return saturated;
    }

private:
    using Index = std::uint16_t;
    struct Chain {
        Index first{};
        Index last{};
    };
    static constexpr size_t BUCKETS = 64;
    static size_t Bucket(VkBuffer buffer) noexcept {
        const u64 key = std::bit_cast<u64>(buffer);
        return ((key >> 4) ^ (key >> 10) ^ (key >> 16)) % BUCKETS;
    }

    void Add(BufferAccess access) {
        if (saturated) {
            return;
        }
        auto& chain = buckets[Bucket(access.buffer)];
        for (auto i = chain.first; i != 0; i = next[i - 1]) {
            BufferAccess& noted = ranges[i - 1];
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
        const auto index = static_cast<Index>(ranges.size());
        if (chain.first == 0) {
            chain.first = index;
        } else {
            next[chain.last - 1] = index;
        }
        chain.last = index;
        next[index - 1] = 0;
    }

    std::array<Chain, BUCKETS> buckets{};
    std::array<Index, MAX_RANGES> next{};
    std::vector<BufferAccess> ranges;
    bool saturated{false};
};

class PassReadTracker {
public:
    static constexpr u64 WHOLE = ~u64{0};

    void NoteRead(const void* resource, u64 begin, u64 end) {
        if (begin >= end) {
            return;
        }
        const size_t bucket = Bucket(resource);
        for (size_t i = heads[bucket]; i != 0; i = resources[i - 1].next) {
            Reads& reads = resources[i - 1];
            if (reads.resource == resource) {
                reads.recent.Join(begin, end);
                return;
            }
        }
        resources.push_back({resource, {begin, end}, {}, heads[bucket]});
        heads[bucket] = resources.size();
    }

    [[nodiscard]] bool CoversAllReads() const noexcept {
        return unknown_recent || unknown_ordered;
    }

    void NoteUnknownRead() noexcept {
        unknown_recent = true;
    }

    void OnBarrier() noexcept {
        if (CoversAllReads()) {
            unknown_ordered = true;
            unknown_recent = false;
            any_ordered = true;
            return;
        }
        for (Reads& reads : resources) {
            if (!reads.recent.Empty()) {
                reads.ordered.Join(reads.recent.begin, reads.recent.end);
                reads.recent = {};
                any_ordered = true;
            }
        }
    }

    [[nodiscard]] bool AnyOrdered() const noexcept {
        return any_ordered;
    }

    [[nodiscard]] bool WriteConflicts(const void* resource, u64 begin, u64 end) const noexcept {
        if (!any_ordered || begin >= end) {
            return false;
        }
        if (unknown_ordered) {
            return true;
        }
        for (size_t i = heads[Bucket(resource)]; i != 0; i = resources[i - 1].next) {
            const Reads& reads = resources[i - 1];
            if (reads.resource == resource) {
                return reads.ordered.begin < end && begin < reads.ordered.end;
            }
        }
        return false;
    }

    void Clear() noexcept {
        if (!resources.empty()) {
            heads.fill(0);
            resources.clear();
        }
        unknown_recent = false;
        unknown_ordered = false;
        any_ordered = false;
    }

private:
    struct Span {
        u64 begin{};
        u64 end{};

        [[nodiscard]] bool Empty() const noexcept {
            return begin >= end;
        }
        void Join(u64 other_begin, u64 other_end) noexcept {
            if (Empty()) {
                begin = other_begin;
                end = other_end;
                return;
            }
            begin = (std::min)(begin, other_begin);
            end = (std::max)(end, other_end);
        }
    };
    struct Reads {
        const void* resource{};
        Span recent;
        Span ordered;
        size_t next{};
    };

    static constexpr size_t BUCKETS = 64;
    static size_t Bucket(const void* resource) noexcept {
        const auto key = reinterpret_cast<std::uintptr_t>(resource);
        return ((key >> 4) ^ (key >> 12)) % BUCKETS;
    }

    std::array<size_t, BUCKETS> heads{};
    std::vector<Reads> resources;
    bool unknown_recent{false};
    bool unknown_ordered{false};
    bool any_ordered{false};
};

}
