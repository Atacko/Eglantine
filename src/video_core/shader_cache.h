// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2020 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <exception>
#include <memory>
#include <mutex>
#include <span>
#include <unordered_set>
#include "video_core/page_filter.h"
#include "common/container/unordered_map.h"
#include <utility>
#include <vector>

#include "common/common_types.h"
#include <ranges>
#include "video_core/control/channel_state_cache.h"
#include "video_core/host1x/gpu_device_memory_manager.h"
#include "video_core/rasterizer_interface.h"
#include "video_core/shader_environment.h"

namespace Tegra {
class MemoryManager;
}

namespace Tegra::Control {
struct ChannelState;
}

namespace VideoCommon {

class GenericEnvironment;

struct ShaderInfo {
    u64 unique_hash{};
    size_t size_bytes{};
    std::shared_ptr<const LoweredNativeCode> lowered_native;
    bool writes_fragment_depth{};
};

class ShaderCache : public VideoCommon::ChannelSetupCaches<VideoCommon::ChannelInfo> {
    static constexpr u64 YUZU_PAGEBITS = 14;
    static constexpr u64 YUZU_PAGESIZE = u64(1) << YUZU_PAGEBITS;

    static constexpr size_t NUM_PROGRAMS = 6;

    struct Entry {
        VAddr addr_start;
        VAddr addr_end;
        std::shared_ptr<const ShaderInfo> data;

        bool is_memory_marked = true;

        bool Overlaps(VAddr start, VAddr end) const noexcept {
            return start < addr_end && addr_start < end;
        }
    };

public:
    VideoCommon::PageFilter page_filter;

    void InvalidateRegion(VAddr addr, size_t size);

    void InvalidateRegions(std::span<const std::pair<DAddr, size_t>> sequences);

    void OnCacheInvalidation(VAddr addr, size_t size);

    void SyncGuestHost();

    std::vector<u64> seen_mesh_states;

    std::vector<u64> RefreshDebugRejections(bool unrejected);

    [[nodiscard]] std::array<u64, NUM_PROGRAMS> GraphicsNativeKeys(
        const std::array<u64, NUM_PROGRAMS>& unique_hashes) const;

    [[nodiscard]] u64 ComputeNativeKey();

    [[nodiscard]] bool LegacyVertexLowering(u64 unique_hash) const;

    bool RequestLegacyVertexLowering(u64 unique_hash);

    bool DropShader(u64 unique_hash);

protected:
    struct GraphicsEnvironments {
        std::array<GraphicsEnvironment, NUM_PROGRAMS> envs;
        std::array<Shader::Environment*, NUM_PROGRAMS> env_ptrs{};

        std::span<Shader::Environment* const> Span() const noexcept {
            return std::span(env_ptrs.begin(), std::ranges::find(env_ptrs, nullptr));
        }
    };

    explicit ShaderCache(Tegra::MaxwellDeviceMemoryManager& device_memory);

    Tegra::MaxwellDeviceMemoryManager& device_memory;

    bool RefreshStages(std::array<u64, NUM_PROGRAMS>& unique_hashes);

    u64 InvalidationSerial() const noexcept {
        return invalidation_serial.load(std::memory_order_acquire);
    }

    std::shared_ptr<const ShaderInfo> ComputeShader();

    void GetGraphicsEnvironments(GraphicsEnvironments& result,
                                 const std::array<u64, NUM_PROGRAMS>& unique_hashes);

    std::array<std::shared_ptr<const ShaderInfo>, NUM_PROGRAMS> shader_infos{};
    bool last_shaders_valid = false;
    u64 nx2_resolved_epoch{};
    u64 nx2_resolved_map{};
    std::array<std::pair<u64, u64>, NUM_PROGRAMS> nx2_code_ranges{};

private:
    friend struct ShaderCacheTestAccess;

    std::shared_ptr<const ShaderInfo> TryGet(VAddr addr) const;

    std::shared_ptr<const ShaderInfo> TryGetResolved(GPUVAddr shader_addr, size_t memory_id,
                                                    u64 map_serial, u64 inv_serial,
                                                    std::optional<VAddr>& out_cpu_addr);
    void CacheResolved(GPUVAddr shader_addr, size_t memory_id, u64 map_serial, u64 inv_serial,
                       const std::shared_ptr<const ShaderInfo>& info) noexcept;

    void Register(const std::shared_ptr<const ShaderInfo>& data, VAddr addr, size_t size);

    void InvalidatePagesInRegion(VAddr addr, size_t size);

    void RemovePendingShaders();

    void InvalidatePageEntries(std::vector<Entry*>& entries, VAddr addr, VAddr addr_end);

    void RemoveEntryFromInvalidationCache(const Entry* entry);

    void UnmarkMemory(Entry* entry);

    std::shared_ptr<const ShaderInfo> MakeShaderInfo(GenericEnvironment& env, VAddr cpu_addr);

    void RethrowIfRejected(VAddr addr);
    bool IsRejected(VAddr addr);
    void RememberRejection(VAddr addr);
    u64 MeshStateHash() const;

    mutable std::mutex lookup_mutex;
    std::mutex invalidation_mutex;

    ::Common::unordered_map<u64, std::unique_ptr<Entry>> lookup_cache;
    ::Common::unordered_map<u64, std::vector<Entry*>> invalidation_cache;
    std::vector<Entry*> marked_for_removal;

    std::mutex rejected_mutex;
    ::Common::unordered_map<u64, std::exception_ptr> rejected_native;
    std::atomic<VAddr> rejected_lowest{~VAddr{}};
    std::atomic<VAddr> rejected_highest{};

    mutable std::mutex legacy_vertex_mutex;
    std::unordered_set<u64> legacy_vertex_hashes;

    static constexpr size_t ResolvedShaderCacheSize = 512;
    struct ResolvedShaderCacheEntry {
        GPUVAddr shader_addr{~GPUVAddr{0}};
        size_t memory_id{~size_t{0}};
        u64 map_serial{};
        u64 invalidation_serial{};
        std::shared_ptr<const ShaderInfo> info;
    };
    std::array<ResolvedShaderCacheEntry, ResolvedShaderCacheSize> resolved_shader_cache{};
    std::atomic<u64> invalidation_serial{1};
    u64 graphics_stage_serial{};
};

}
