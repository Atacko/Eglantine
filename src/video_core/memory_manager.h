// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>
#include <boost/container/small_vector.hpp>

#include "common/common_types.h"
#include "common/multi_level_page_table.h"
#include "common/range_map.h"
#include "common/scratch_buffer.h"
#include "common/sparse_large_vector.h"
#include "video_core/invalidation_accumulator.h"
#include "video_core/cache_types.h"
#include "video_core/host1x/gpu_device_memory_manager.h"
#include "video_core/pte_kind.h"

namespace VideoCore {
class RasterizerInterface;
}

namespace Core {
class System;
}

namespace Tegra {

class MemoryManager final {
public:
    explicit MemoryManager(Core::System& system_, u64 address_space_bits_ = 40,
                           GPUVAddr split_address = 1ULL << 34, u64 big_page_bits_ = 16,
                           u64 page_bits_ = 12);
    explicit MemoryManager(Core::System& system_, MaxwellDeviceMemoryManager& memory_,
                           u64 address_space_bits_ = 40, GPUVAddr split_address = 1ULL << 34,
                           u64 big_page_bits_ = 16, u64 page_bits_ = 12);
    ~MemoryManager();

    void SetNativeSyncpointShim(GPUVAddr address);
    [[nodiscard]] GPUVAddr GetNativeSyncpointShim() const noexcept {
        return native_syncpoint_shim.load(std::memory_order_acquire);
    }
    static constexpr u32 NumShimSyncpoints = 192;

    void EnableNativeTiling() {
        native_tiling = true;
    }
    bool UsesNativeTiling() const {
        return native_tiling;
    }
    bool IsShuttingDown() const;

    static constexpr bool HAS_FLUSH_INVALIDATION = true;

    inline size_t GetID() const noexcept {
        return unique_identifier;
    }

    void BindRasterizer(VideoCore::RasterizerInterface* rasterizer);

    [[nodiscard]] std::optional<DAddr> GpuToCpuAddress(GPUVAddr addr) const {
        if (!IsWithinGPUAddressRange(addr)) {
            return std::nullopt;
        }
        const u64 serial = GetMapSerial();
        return UsesNativeTiling() ? TranslatePage(addr) : CachedAddress(addr, serial);
    }

    [[nodiscard]] std::optional<DAddr> GpuToCpuAddress(GPUVAddr addr, std::size_t size) const;

    template <typename T>
    [[nodiscard]] T Read(GPUVAddr addr) const;

    struct ReadPageCache {
        GPUVAddr page{~GPUVAddr{0}};
        const u8* pointer{};
    };

    [[nodiscard]] u32 ReadU32(GPUVAddr addr, ReadPageCache& cache) const;

    template <typename T>
    void Write(GPUVAddr addr, T data);

    [[nodiscard]] u8* GetPointer(GPUVAddr addr);
    [[nodiscard]] const u8* GetPointer(GPUVAddr addr) const;

    template <typename T>
    [[nodiscard]] inline T* GetPointer(GPUVAddr addr) noexcept {
        const auto address = GpuToCpuAddress(addr);
        if (!address)
            return {};
        return memory.GetPointer<T>(*address);
    }

    template <typename T>
    [[nodiscard]] inline const T* GetPointer(GPUVAddr addr) const noexcept {
        return GetPointer<T*>(addr);
    }

    void ReadBlock(GPUVAddr gpu_src_addr, void* dest_buffer, std::size_t size, VideoCommon::CacheType which = VideoCommon::CacheType::All) const;
    void WriteBlock(GPUVAddr gpu_dest_addr, const void* src_buffer, std::size_t size, VideoCommon::CacheType which = VideoCommon::CacheType::All);
    void CopyBlock(GPUVAddr gpu_dest_addr, GPUVAddr gpu_src_addr, std::size_t size, VideoCommon::CacheType which = VideoCommon::CacheType::All);

    void ReadBlockUnsafe(GPUVAddr gpu_src_addr, void* dest_buffer, std::size_t size) const;
    void WriteBlockUnsafe(GPUVAddr gpu_dest_addr, const void* src_buffer, std::size_t size);

    void ReadWordsUnsafe(GPUVAddr gpu_src_addr, u32* dest, std::size_t count) const;
    void WriteBlockCached(GPUVAddr gpu_dest_addr, const void* src_buffer, std::size_t size);
    void WriteWordsCached(GPUVAddr gpu_dest_addr, const u32* words, std::size_t count);

    [[nodiscard]] bool IsGranularRange(GPUVAddr gpu_addr, std::size_t size) const;

    [[nodiscard]] bool IsContinuousRange(GPUVAddr gpu_addr, std::size_t size) const;

    [[nodiscard]] bool IsMappedContinuouslyTo(GPUVAddr gpu_addr, DAddr dev_addr,
                                              std::size_t size) const;

    [[nodiscard]] bool IsFullyMappedRange(GPUVAddr gpu_addr, std::size_t size) const;

    boost::container::small_vector<std::pair<GPUVAddr, std::size_t>, 32> GetSubmappedRange(
        GPUVAddr gpu_addr, std::size_t size) const;

    boost::container::small_vector<std::pair<DAddr, std::size_t>, 32> GetSubmappedDeviceRange(
        GPUVAddr gpu_addr, std::size_t size) const;

    GPUVAddr Map(GPUVAddr gpu_addr, DAddr dev_addr, std::size_t size,
                 PTEKind kind = PTEKind::INVALID, bool is_big_pages = true);
    GPUVAddr MapSparse(GPUVAddr gpu_addr, std::size_t size, bool is_big_pages = true);
    void Unmap(GPUVAddr gpu_addr, std::size_t size);

    void FlushQueryResults(GPUVAddr gpu_addr, size_t size) const;

    void PreserveMapping(GPUVAddr gpu_addr, std::size_t size);

    void FlushRegion(GPUVAddr gpu_addr, size_t size,
                     VideoCommon::CacheType which = VideoCommon::CacheType::All) const;

    void InvalidateRegion(GPUVAddr gpu_addr, size_t size,
                          VideoCommon::CacheType which = VideoCommon::CacheType::All) const;

    bool IsMemoryDirty(GPUVAddr gpu_addr, size_t size,
                       VideoCommon::CacheType which = VideoCommon::CacheType::All) const;

    size_t MaxContinuousRange(GPUVAddr gpu_addr, size_t size) const;

    size_t MaxContinuousRangeUncached(GPUVAddr gpu_addr, size_t size) const;

    boost::container::small_vector<std::pair<GPUVAddr, std::size_t>, 32> GetSubmappedRangeUncached(
        GPUVAddr gpu_addr, std::size_t size) const;

    bool IsWithinGPUAddressRange(GPUVAddr gpu_addr) const {
        return gpu_addr < address_space_size;
    }

    PTEKind GetPageKind(GPUVAddr gpu_addr) const;

    size_t GetMemoryLayoutSize(GPUVAddr gpu_addr,
                               size_t max_size = (std::numeric_limits<size_t>::max)()) const;

    [[nodiscard]] u64 GetMapSerial() const noexcept {
        return map_serial.load(std::memory_order_acquire);
    }

    size_t GetMemoryLayoutSizeUncached(GPUVAddr gpu_addr) const;

    void FlushCaching();

    void AccumulateInvalidation(GPUVAddr gpu_addr, std::size_t size) {
        NoteDeferredCodeWrite(gpu_addr, size);
        accumulator.Add(gpu_addr, size);
    }
    void NoteDeferredCodeWrite(GPUVAddr gpu_addr, std::size_t size) const;

    const u8* GetSpan(const GPUVAddr src_addr, const std::size_t size) const;
    u8* GetSpan(const GPUVAddr src_addr, const std::size_t size);

private:
    template <typename FuncMapped, typename FuncReserved, typename FuncUnmapped>
    inline void MemoryOperation(GPUVAddr gpu_src_addr, std::size_t size, bool is_big_page, FuncMapped&& func_mapped, FuncReserved&& func_reserved, FuncUnmapped&& func_unmapped) const;

    struct MappingSnapshot {
        struct Run {
            GPUVAddr begin;
            GPUVAddr end;
            DAddr device_addr;
        };
        std::vector<Run> runs;
        std::vector<std::pair<s64, PTEKind>> kinds;
    };

    template <bool is_gpu_address>
    bool SubmappedRangeFromRuns(
        GPUVAddr gpu_addr, std::size_t size,
        boost::container::small_vector<
            std::pair<std::conditional_t<is_gpu_address, GPUVAddr, DAddr>, std::size_t>, 32>&
            result) const;

    void UpdateContinuousRuns(GPUVAddr gpu_addr, size_t size);
    const MappingSnapshot& CurrentSnapshot() const;

    void ReadBlockImpl(GPUVAddr gpu_src_addr, void* dest_buffer, std::size_t size, VideoCommon::CacheType which, bool unsafe) const;

    enum class WriteMode { Safe, Unsafe, Cached };

    template <WriteMode mode>
    void WriteBlockImpl(GPUVAddr gpu_dest_addr, const void* src_buffer, std::size_t size,
                        VideoCommon::CacheType which = VideoCommon::CacheType::None);

    [[nodiscard]] std::size_t PageEntryIndex(GPUVAddr gpu_addr, bool is_big_page) const {
        if (is_big_page) {
            return (gpu_addr >> big_page_bits) & big_page_table_mask;
        } else {
            return (gpu_addr >> page_bits) & page_table_mask;
        }
    }

    inline bool IsBigPageContinuous(size_t big_page_index) const;
    inline void SetBigPageContinuous(size_t big_page_index, bool value);

    template <bool is_gpu_address>
    void GetSubmappedRangeImpl(
        GPUVAddr gpu_addr, std::size_t size,
        boost::container::small_vector<std::pair<std::conditional_t<is_gpu_address, GPUVAddr, DAddr>, std::size_t>, 32>& result) const;

    std::atomic<GPUVAddr> native_syncpoint_shim{};
    Core::System& system;
    MaxwellDeviceMemoryManager& memory;

    const u64 address_space_bits;
    GPUVAddr split_address;
    static constexpr size_t page_bits{12};
    static constexpr size_t page_size{1ULL << page_bits};
    static constexpr size_t page_mask{page_size - 1ULL};
    u64 address_space_size;
    u64 page_table_mask;
    static constexpr u64 cpu_page_bits{12};

    const u64 big_page_bits;
    u64 big_page_size;
    u64 big_page_mask;
    u64 big_page_table_mask;

    VideoCore::RasterizerInterface* rasterizer = nullptr;

    enum class EntryType : u64 {
        Free = 0,
        Reserved = 1,
        Mapped = 2,
    };

    std::vector<u64> entries;
    std::vector<u64> big_entries;

    GPUVAddr PageTableOp(GPUVAddr gpu_addr, [[maybe_unused]] DAddr dev_addr, size_t size, PTEKind kind, EntryType entry_type);
    GPUVAddr BigPageTableOp(GPUVAddr gpu_addr, [[maybe_unused]] DAddr dev_addr, size_t size, PTEKind kind, EntryType entry_type);

    [[nodiscard]] EntryType GetEntry(size_t position, bool is_big_page) const {
        const size_t page = position >> (is_big_page ? big_page_bits : page_bits);
        const u64 word = (is_big_page ? big_entries : entries)[page / 32];
        return static_cast<EntryType>((word >> (2 * (page % 32))) & 3);
    }

    [[nodiscard]] std::optional<DAddr> TranslatePage(GPUVAddr addr) const {
        const bool big = GetEntry(addr, true) == EntryType::Mapped;
        if (!big && GetEntry(addr, false) != EntryType::Mapped) {
            return std::nullopt;
        }
        const size_t index = PageEntryIndex(addr, big);
        const DAddr page = big ? big_page_table_dev[index] : page_table[index];
        const DAddr device_addr =
            (page << cpu_page_bits) + (addr & (big ? big_page_mask : page_mask));
        if ((device_addr >> MaxwellDeviceMemoryManager::AS_BITS) != 0) {
            ReportInvalidAddress(addr, device_addr);
            return std::nullopt;
        }
        return device_addr;
    }

    static void ReportInvalidAddress(GPUVAddr gpu_addr, DAddr device_addr);
    [[nodiscard]] std::optional<DAddr> CachedAddress(GPUVAddr gpu_addr, u64 serial) const;

    inline void SetEntry(size_t position, EntryType entry, bool is_big_page);

    Common::MultiLevelPageTable<u32> page_table;
    mutable Common::RangeMap<GPUVAddr, PTEKind> kind_map;
    Common::SparseLargeVector<u32> big_page_table_dev;

    std::vector<u64> big_page_continuous;
    boost::container::small_vector<std::pair<DAddr, std::size_t>, 32> page_stash{};
    boost::container::small_vector<std::pair<DAddr, std::size_t>, 32> page_stash2{};

    bool native_tiling{};
    mutable std::mutex guard;
    std::atomic<u64> map_serial{};

    struct ContinuousRun {
        GPUVAddr end;
        DAddr device_addr;
    };
    std::map<GPUVAddr, ContinuousRun> continuous_runs;
    mutable std::shared_ptr<const MappingSnapshot> snapshot;
    mutable u64 snapshot_serial{};
    mutable std::mutex runs_guard;

    static constexpr size_t continuous_bits = 64;

    const size_t unique_identifier;
    VideoCommon::InvalidationAccumulator accumulator;

    static std::atomic<size_t> unique_identifier_generator;

    Common::ScratchBuffer<u8> tmp_buffer;
};

}
