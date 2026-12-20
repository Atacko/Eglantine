// SPDX-FileCopyrightText: Copyright (c) 2026 seedds (nxnative)
// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT


#pragma once

#include <algorithm>
#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <unordered_set>
#include <utility>
#include <vector>

#include "common/common_types.h"
#include "video_core/nvn/timestamp_mode.h"
#include "video_core/vulkan_common/vulkan_device.h"
#include "video_core/vulkan_common/vulkan_memory_allocator.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace VideoCommon::Nvn {
class GuestMemory;
}

namespace Vulkan::Nvn {

namespace CounterType {
constexpr u32 Timestamp = 0x0;
constexpr u32 SamplesPassed = 0x1;
constexpr u32 TimestampTop = 0x10;
}

namespace ConditionMode {
constexpr u32 RenderIfEqual = 0;
constexpr u32 RenderIfNotEqual = 1;
}

struct QueryRef {
    u32 block{};
    u32 slot{};
};

struct CounterBatch {
    static constexpr u32 MAX_EVENTS = 4096;
    enum class Event : u8 { Query = 0, Reset = 1, Report = 2 };
    struct Report {
        VkBuffer buffer{};
        u64 offset{};
        const void* pool{};
    };
    std::vector<Event> events;
    std::vector<QueryRef> queries;
    std::vector<Report> reports;

    [[nodiscard]] bool Empty() const noexcept {
        return events.empty();
    }
    [[nodiscard]] bool HasReports() const noexcept {
        return !reports.empty();
    }
    [[nodiscard]] bool Room(u32 count) const noexcept {
        return events.size() + count <= MAX_EVENTS;
    }
    void AddQuery(QueryRef query) {
        events.push_back(Event::Query);
        queries.push_back(query);
    }
    void AddReset() {
        if (events.empty() || events.back() != Event::Reset) {
            events.push_back(Event::Reset);
        }
    }
    void AddReport(VkBuffer buffer, u64 offset, const void* pool) {
        events.push_back(Event::Report);
        reports.push_back({buffer, offset, pool});
        PoolBounds& bounds = PoolBoundsFor(pool);
        bounds.begin = (std::min)(bounds.begin, offset);
        bounds.end = (std::max)(bounds.end, offset + sizeof(u64));
    }
    [[nodiscard]] bool Writes(const void* pool, u64 offset, u64 size,
                              size_t limit = ~size_t{0}) const noexcept {
        if (limit == 0) {
            return false;
        }
        const PoolBounds* bounds = nullptr;
        for (const PoolBounds& candidate : pool_bounds) {
            if (candidate.pool == pool) {
                bounds = &candidate;
                break;
            }
        }
        if (bounds == nullptr || offset >= bounds->end || offset + size <= bounds->begin) {
            return false;
        }
        const size_t count = (std::min)(limit, reports.size());
        for (size_t i = 0; i < count; ++i) {
            const Report& report = reports[i];
            if (report.pool == pool && report.offset < offset + size &&
                offset < report.offset + sizeof(u64)) {
                return true;
            }
        }
        return false;
    }
    void Clear() noexcept {
        events.clear();
        queries.clear();
        reports.clear();
        pool_bounds.clear();
    }

private:
    struct PoolBounds {
        const void* pool{};
        u64 begin{~u64{0}};
        u64 end{0};
    };
    [[nodiscard]] PoolBounds& PoolBoundsFor(const void* pool) noexcept {
        for (PoolBounds& bounds : pool_bounds) {
            if (bounds.pool == pool) {
                return bounds;
            }
        }
        pool_bounds.push_back({pool, ~u64{0}, 0});
        return pool_bounds.back();
    }
    std::vector<PoolBounds> pool_bounds;
};

class AreaRing {
public:
    explicit AreaRing(u32 size_) : size{size_} {}

    template <typename Wait>
    [[nodiscard]] u32 Allocate(u64 seq, u32 bytes, Wait&& wait) {
        bytes = (std::max)((bytes + 15u) & ~15u, 16u);
        if (head + bytes > size) {
            Reclaim(head, size, seq, wait);
            head = 0;
        }
        const u32 begin = head;
        Reclaim(begin, begin + bytes, seq, wait);
        head = begin + bytes;
        uses.push_back({begin, head, seq});
        return begin;
    }
    [[nodiscard]] size_t Live() const noexcept {
        return uses.size();
    }

private:
    struct Use {
        u32 begin;
        u32 end;
        u64 seq;
    };
    template <typename Wait>
    void Reclaim(u32 begin, u32 end, u64 seq, Wait& wait) {
        while (!uses.empty() && uses.front().begin < end && begin < uses.front().end) {
            const Use old = uses.front();
            uses.pop_front();
            if (old.seq != seq) {
                wait(old.seq, old.begin);
            }
        }
    }

    u32 size;
    u32 head{0};
    std::deque<Use> uses;
};

struct QueryBlock {
    vk::QueryPool occlusion;
    vk::QueryPool timestamp;
    u32 occlusion_used{};
    u32 timestamp_used{};
};

struct TimestampReport {
    QueryRef query;
    u64 address{};
    u8* host{};
    std::shared_ptr<void> owner;
};

struct CounterFlight {
    std::vector<QueryBlock> blocks;
    std::vector<TimestampReport> timestamps;
    std::vector<TimestampReport> traced_samples;
};

struct CounterEngineStats {
    std::atomic<u64> conditions_gpu{};
    std::atomic<u64> conditions_prefetched{};
    std::atomic<u64> conditions_cpu{};
    std::atomic<u64> conditions_unresolved{};
    std::atomic<u64> conditions_false{};
    std::atomic<u64> ops_gated{};
    std::atomic<u64> ops_skipped{};
    std::atomic<u64> reports_timestamp{};
    std::atomic<u64> reports_samples{};
    std::atomic<u64> reports_value{};
    std::atomic<u64> reports_samples_uncounted{};
    std::atomic<u64> reports_unsupported_type{};
    std::atomic<u64> resets{};
    std::atomic<u64> occlusion_folds{};
};

class CounterEngine {
public:
    static constexpr u32 MAX_QUEUES = 64;
    static constexpr u32 ACCUMULATOR_STRIDE = 16;
    static constexpr u32 SLOT_SIZE = 64;
    static constexpr u32 SLOT_COUNT = 2048;
    static constexpr u32 BLOCK_QUERIES = 128;
    static constexpr u32 REPORT_PAIR_SPAN = 24;
    static constexpr u32 RESOLVE_RING_SIZE = 2u << 20;
    static constexpr u32 RESOLVE_CHUNK_EVENTS = 256;

    CounterEngine(const Device& device, MemoryAllocator& allocator,
                  std::function<void(const std::function<void(vk::CommandBuffer)>&)> immediate_submit,
                  std::function<bool(u64)> wait_completed, bool allow_conditional_rendering,
                  bool allow_in_pass_queries);
    ~CounterEngine();

    [[nodiscard]] bool GpuConditions() const noexcept {
        return gpu_conditions;
    }
    [[nodiscard]] bool TimestampInPass() const noexcept {
        return host_reset;
    }
    [[nodiscard]] bool InPassQueries() const noexcept {
        return in_pass_queries;
    }
    [[nodiscard]] VkBuffer Scratch() const noexcept {
        return *scratch;
    }
    [[nodiscard]] CounterEngineStats& Stats() noexcept {
        return stats;
    }

    [[nodiscard]] u32 AllocateSlot(u64 seq);
    [[nodiscard]] u32 AllocateSlots(u64 seq, u32 count);
    [[nodiscard]] u64 SlotsAllocated() const noexcept {
        return next_slot;
    }


    struct ConditionInput {
        VkBuffer a_buffer;
        u64 a_offset;
        VkBuffer b_buffer;
        u64 b_offset;
        u32 mode;
    };
    static constexpr u32 MAX_CONDITION_BATCH = 256;

    void RecordCondition(vk::CommandBuffer cmd, VkBuffer a_buffer, u64 a_offset, VkBuffer b_buffer,
                         u64 b_offset, u32 mode, u32 slot_offset);
    void RecordConditions(vk::CommandBuffer cmd, std::span<const ConditionInput> conditions,
                          u32 first_slot);

    void BeginConditional(vk::CommandBuffer cmd, u32 slot_offset) const;
    void EndConditional(vk::CommandBuffer cmd) const;


    [[nodiscard]] QueryRef BeginOcclusion(vk::CommandBuffer cmd, CounterFlight& flight);
    void EndOcclusion(vk::CommandBuffer cmd, CounterFlight& flight, QueryRef query);
    void FoldOcclusion(vk::CommandBuffer cmd, CounterFlight& flight, QueryRef query, u32 queue,
                       u64 seq);
    void ResetAccumulator(vk::CommandBuffer cmd, u32 queue);
    void CopyAccumulator(vk::CommandBuffer cmd, u32 queue, VkBuffer dst, u64 dst_offset);
    void ResolveBatch(vk::CommandBuffer cmd, CounterFlight& flight, CounterBatch& batch, u32 queue,
                      u64 seq, bool trailing_barrier = true);

    void WriteTimestamp(vk::CommandBuffer cmd, CounterFlight& flight, bool top_of_pipe,
                        TimestampReport report);

    void Complete(CounterFlight& flight, VideoCommon::Nvn::GuestMemory* memory,
                  VideoCommon::Nvn::FrameReportClock& report_clock);

    [[nodiscard]] u64 TicksToNanoseconds(u64 ticks);

private:
    void Sync(vk::CommandBuffer cmd) const;
    void Dispatch(vk::CommandBuffer cmd, u32 base_word, u32 mode, u32 accumulator_word) const;
    [[nodiscard]] u32 AllocateArea(u64 seq, u32 bytes);
    QueryBlock& BlockWithRoom(CounterFlight& flight, bool occlusion, u32& index);
    QueryBlock NewBlock();
    void ResetBlock(QueryBlock& block);

    const Device& device;
    const vk::DeviceDispatch& dld;
    std::function<bool(u64)> wait_completed;
    bool gpu_conditions{};
    bool precise_occlusion{};
    bool host_reset{};
    bool in_pass_queries{};
    double timestamp_period{1.0};
    u64 timestamp_mask{~u64{0}};

    vk::Buffer scratch;
    vk::DescriptorPool descriptor_pool;
    vk::DescriptorSetLayout set_layout;
    vk::DescriptorSets descriptor_sets;
    vk::PipelineLayout pipeline_layout;
    vk::ShaderModule module;
    vk::Pipeline pipeline;

    u64 next_slot{0};
    std::vector<u64> slot_seq;
    std::vector<std::pair<VkBuffer, VkBufferCopy>> condition_copies;
    std::vector<VkBufferCopy> condition_regions;
    AreaRing area_ring{RESOLVE_RING_SIZE};
    std::vector<VkBufferCopy> report_regions;
    std::unordered_set<u64> region_offsets;

    std::mutex block_mutex;
    std::vector<QueryBlock> free_blocks;

    VideoCommon::Nvn::GpuClockMap clock_map{VideoCommon::Nvn::GpuClockMap::PolicyFromEnvironment()};
    u64 last_ticks{};
    u64 tick_epoch{};

    CounterEngineStats stats;
};

}
