// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later


#pragma once

#include <algorithm>
#include <bitset>
#include <span>
#include <vector>

#include "common/common_types.h"
#include "common/container/unordered_map.h"
#include "video_core/nvn/record.h"

namespace Vulkan::Nvn {

struct VertexStageLimits {
    u32 min_draws;
    u64 max_range_bytes;
    u64 max_total_bytes;
    u64 max_gap_bytes;
    u64 max_span_bytes;
};

inline constexpr VertexStageLimits VERTEX_STAGE_LIMITS{
    .min_draws = 32,
    .max_range_bytes = u64{1} << 20,
    .max_total_bytes = u64{64} << 20,
    .max_gap_bytes = u64{4} << 10,
    .max_span_bytes = u64{2} << 20,
};

inline constexpr u64 VTX_MIRROR_COPY_BYTES = u64{4} << 20;

class StagedVertexPages {
public:
    void Clear() {
        pages.reset();
    }

    void Note(u64 address, u64 size) {
        if (!size) {
            return;
        }
        const u64 first = address >> SHIFT;
        const u64 last = (address + size - 1) >> SHIFT;
        if (last - first >= COUNT) {
            pages.set();
            return;
        }
        for (u64 page = first; page <= last; ++page) {
            pages[Slot(page)] = true;
        }
    }

    [[nodiscard]] bool MayOverlap(u64 address, u64 size) const {
        if (!size) {
            return false;
        }
        const u64 first = address >> SHIFT;
        const u64 last = (address + size - 1) >> SHIFT;
        if (last - first >= 32) {
            return true;
        }
        for (u64 page = first; page <= last; ++page) {
            if (pages[Slot(page)]) {
                return true;
            }
        }
        return false;
    }

private:
    static constexpr u32 SHIFT = 18;
    static constexpr size_t COUNT = 2048;
    static constexpr size_t Slot(u64 page) {
        return (page ^ (page >> 11)) % COUNT;
    }
    std::bitset<COUNT> pages;
};

struct VertexStageScan {
    std::vector<VideoCommon::Nvn::BufferRange> ranges;
    u32 draws{};
    u64 bytes{};
    bool capped{};
    const u64* end{};
    Common::unordered_map<u64, size_t> index;

    void Clear() {
        ranges.clear();
        index.clear();
        draws = 0;
        bytes = 0;
        capped = false;
        end = nullptr;
    }
};

template <typename Keeps>
struct SpanWindow {
    Keeps keeps;
    bool crossed{};

    [[nodiscard]] bool operator()(VideoCommon::Nvn::Op op) {
        namespace VC = VideoCommon::Nvn;
        if (op == VC::Op::SetRenderTargets) {
            crossed = true;
            return true;
        }
        if (crossed && (op == VC::Op::Barrier || op == VC::Op::SetRenderCondition ||
                        op == VC::Op::CallList)) {
            return false;
        }
        return keeps(op);
    }
};
template <typename Keeps>
SpanWindow(Keeps) -> SpanWindow<Keeps>;

struct IndexStageFilter {
    bool enabled{};
    bool uint8_indices{};
};

[[nodiscard]] constexpr u32 VertexStageIndexSize(u32 type) noexcept {
    return type <= 2 ? 1u << type : 0u;
}

[[nodiscard]] constexpr bool VertexStageBindsIndices(const VideoCommon::Nvn::DrawIndexedPayload& p,
                                                     bool uint8_indices) noexcept {
    return p.indirect == 0 && p.count_address == 0 && p.count != 0 && p.index_address != 0 &&
           p.mode != 2 && p.mode != 7 && p.mode != 8 && VertexStageIndexSize(p.index_type) != 0 &&
           (p.index_type != 0 || uint8_indices);
}

template <typename KeepsPass>
void ScanPassVertexRanges(std::span<const u64> records,
                          std::span<const VideoCommon::Nvn::BufferRange> bound,
                          const VertexStageLimits& limits, const IndexStageFilter& indices,
                          KeepsPass&& keeps_pass, VertexStageScan& out) {
    namespace VC = VideoCommon::Nvn;
    out.Clear();
    const auto add = [&](const VC::BufferRange& range) {
        if (range.address == 0 || range.size == 0 || range.size > limits.max_range_bytes) {
            return;
        }
        const auto [it, inserted] = out.index.try_emplace(range.address, out.ranges.size());
        if (inserted) {
            if (out.bytes + range.size > limits.max_total_bytes) {
                out.index.erase(it);
                out.capped = true;
                return;
            }
            out.ranges.push_back(range);
            out.bytes += range.size;
            return;
        }
        VC::BufferRange& known = out.ranges[it->second];
        if (range.size > known.size) {
            if (out.bytes + (range.size - known.size) <= limits.max_total_bytes) {
                out.bytes += range.size - known.size;
                known.size = range.size;
            } else {
                out.capped = true;
            }
        }
    };
    for (const VC::BufferRange& range : bound) {
        add(range);
    }
    VC::RecordReader reader{records.data(), records.size()};
    out.end = records.data();
    while (true) {
        const u64* const before = reader.Cursor();
        const VC::RecordHeader* header = reader.Next();
        if (header == nullptr) {
            out.end = before;
            return;
        }
        const auto op = VC::RecordOp(header);
        if (!keeps_pass(op)) {
            out.end = before;
            return;
        }
        if (op == VC::Op::Draw) {
            ++out.draws;
        } else if (op == VC::Op::DrawIndexed) {
            ++out.draws;
            if (indices.enabled &&
                VC::RecordPayloadSize(header) >= sizeof(VC::DrawIndexedPayload)) {
                const auto* draw = VC::RecordPayload<VC::DrawIndexedPayload>(header);
                if (VertexStageBindsIndices(*draw, indices.uint8_indices)) {
                    add({draw->index_address,
                         u64{draw->count} * VertexStageIndexSize(draw->index_type)});
                }
            }
        } else if (op == VC::Op::BindVertexBuffers &&
                   VC::RecordPayloadSize(header) >= sizeof(VC::BindVertexBuffersPayload)) {
            const auto* payload = VC::RecordPayload<VC::BindVertexBuffersPayload>(header);
            const size_t available =
                (VC::RecordPayloadSize(header) - sizeof(VC::BindVertexBuffersPayload)) /
                sizeof(VC::BufferRange);
            const size_t count = (std::min<size_t>)(payload->count, available);
            const auto* ranges = VC::TrailingArray<VC::BufferRange>(payload);
            for (size_t i = 0; i < count; ++i) {
                add(ranges[i]);
            }
        }
    }
}

struct VertexStageSource {
    u64 pool;
    u64 offset;
    u64 size;
    u64 address;
    u32 span{};
};

struct VertexStageSpan {
    u64 pool;
    u64 begin;
    u64 end;
};

inline u64 CoalesceVertexStageSources(std::span<VertexStageSource> sources,
                                      const VertexStageLimits& limits,
                                      std::vector<VertexStageSpan>& spans) {
    spans.clear();
    std::ranges::sort(sources, [](const VertexStageSource& a, const VertexStageSource& b) {
        return a.pool != b.pool ? a.pool < b.pool : a.offset < b.offset;
    });
    u64 source_bytes = 0;
    for (const VertexStageSource& source : sources) {
        source_bytes += source.size;
    }
    u64 gap_bytes = 0;
    u64 covered = 0;
    for (VertexStageSource& source : sources) {
        const u64 end = source.offset + source.size;
        if (!spans.empty()) {
            VertexStageSpan& open = spans.back();
            const u64 gap = source.offset > open.end ? source.offset - open.end : 0;
            const u64 merged_end = (std::max)(open.end, end);
            if (open.pool == source.pool && gap <= limits.max_gap_bytes &&
                merged_end - open.begin <= limits.max_span_bytes &&
                gap_bytes + gap <= source_bytes) {
                gap_bytes += gap;
                covered += merged_end - open.end;
                open.end = merged_end;
                source.span = static_cast<u32>(spans.size() - 1);
                continue;
            }
        }
        source.span = static_cast<u32>(spans.size());
        spans.push_back({source.pool, source.offset, end});
        covered += source.size;
    }
    return covered;
}

struct VertexStageTask {
    u32 source;
    u32 destination;
    u32 count;
    u32 unused;
};
static_assert(sizeof(VertexStageTask) == 16);

inline constexpr u32 VERTEX_STAGE_TASK_UNITS = 4096;

inline void AppendVertexStageTasks(u64 source_offset, u64 destination_offset, u64 size,
                                   std::vector<VertexStageTask>& tasks) {
    const u64 head = source_offset % 16;
    u64 source_unit = source_offset / 16;
    u64 destination_unit = (destination_offset - head) / 16;
    u64 units = (head + size + 15) / 16;
    while (units != 0) {
        const u64 count = (std::min<u64>)(units, VERTEX_STAGE_TASK_UNITS);
        tasks.push_back({static_cast<u32>(source_unit), static_cast<u32>(destination_unit),
                         static_cast<u32>(count), 0});
        source_unit += count;
        destination_unit += count;
        units -= count;
    }
}

}
