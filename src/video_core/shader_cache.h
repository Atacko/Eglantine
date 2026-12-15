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
    /// Lowered code of a native program, reused when its pipelines are built.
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
    /// Device pages this cache ever registered objects on (InnerInvalidation skips the rest).
    VideoCommon::PageFilter page_filter;

    /// @brief Removes shaders inside a given region
    /// @note Checks for ranges
    /// @param addr Start address of the invalidation
    /// @param size Number of bytes of the invalidation
    void InvalidateRegion(VAddr addr, size_t size);

    void InvalidateRegions(std::span<const std::pair<DAddr, size_t>> sequences);

    /// @brief Unmarks a memory region as cached and marks it for removal
    /// @param addr Start address of the CPU write operation
    /// @param size Number of bytes of the CPU write operation
    void OnCacheInvalidation(VAddr addr, size_t size);

    /// @brief Flushes delayed removal operations
    void SyncGuestHost();

    /// Mesh state hashes pipelines were keyed with (debug server pipeline eviction).
    std::vector<u64> seen_mesh_states;

    /// Drops the cached native programs the debug server rejects (docs/nx2/debug-mcp.md); after
    /// an un-reject also every remembered rejection. Rasterizer thread, between frames. Returns
    /// the shader hashes of the dropped programs.
    std::vector<u64> RefreshDebugRejections(bool unrejected);

    /// Native program keys of the graphics stages bound by the last RefreshStages (0 where a
    /// stage is off or not a native program), for the frame dump.
    [[nodiscard]] std::array<u64, NUM_PROGRAMS> GraphicsNativeKeys(
        const std::array<u64, NUM_PROGRAMS>& unique_hashes) const;

    /// Native program key of the bound compute program, 0 when unknown, for the frame dump.
    [[nodiscard]] u64 ComputeNativeKey();

    /// Whether this native vertex program's direct translation failed before, so it is lowered
    /// to Maxwell instead of the direct Ampere frontend.
    [[nodiscard]] bool LegacyVertexLowering(u64 unique_hash) const;

    /// Asks for the Maxwell lowering of a native vertex program. Returns true when this is a
    /// new request (false when it was already lowered that way).
    bool RequestLegacyVertexLowering(u64 unique_hash);

    /// Drops the cached shader with this unique hash so its next use is translated again.
    /// Returns false when nothing was cached for it.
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

    /// @brief Update the hashes and information of shader stages
    /// @param unique_hashes Shader hashes to store into when a stage is enabled
    /// @return True no success, false on error
    bool RefreshStages(std::array<u64, NUM_PROGRAMS>& unique_hashes);

    u64 InvalidationSerial() const noexcept {
        return invalidation_serial.load(std::memory_order_acquire);
    }

    /// @brief Returns information about the current compute shader
    /// @return Pointer to a valid shader, nullptr on error
    std::shared_ptr<const ShaderInfo> ComputeShader();

    /// @brief Collect the current graphics environments
    void GetGraphicsEnvironments(GraphicsEnvironments& result,
                                 const std::array<u64, NUM_PROGRAMS>& unique_hashes);

    std::array<std::shared_ptr<const ShaderInfo>, NUM_PROGRAMS> shader_infos{};
    bool last_shaders_valid = false;
    /// Nx2Perf MacroReadWriterSet: Tegra::g_nx2_code_epoch read before shader_infos were last
    /// resolved (0: they are not valid), and the device code range of each program (size 0: none).
    u64 nx2_resolved_epoch{};
    u64 nx2_resolved_map{}; ///< GPU map serial they were resolved with
    std::array<std::pair<u64, u64>, NUM_PROGRAMS> nx2_code_ranges{};

private:
    friend struct ShaderCacheTestAccess;

    /// @brief Tries to obtain a cached shader starting in a given address
    /// @note Doesn't check for ranges, the given address has to be the start of the shader
    /// @param addr Start address of the shader, this doesn't cache for region
    /// @return Pointer to a valid shader, nullptr when nothing is found
    std::shared_ptr<const ShaderInfo> TryGet(VAddr addr) const;

    std::shared_ptr<const ShaderInfo> TryGetResolved(GPUVAddr shader_addr, size_t memory_id,
                                                    u64 map_serial, u64 inv_serial,
                                                    std::optional<VAddr>& out_cpu_addr);
    void CacheResolved(GPUVAddr shader_addr, size_t memory_id, u64 map_serial, u64 inv_serial,
                       const std::shared_ptr<const ShaderInfo>& info) noexcept;

    /// @brief Register in the cache a given entry
    /// @param data Shader to store in the cache
    /// @param addr Start address of the shader that will be registered
    /// @param size Size in bytes of the shader
    void Register(const std::shared_ptr<const ShaderInfo>& data, VAddr addr, size_t size);

    /// @brief Invalidate pages in a given region
    /// @pre invalidation_mutex is locked
    void InvalidatePagesInRegion(VAddr addr, size_t size);

    /// @brief Remove shaders marked for deletion
    /// @pre invalidation_mutex is locked
    void RemovePendingShaders();

    /// @brief Invalidates entries in a given range for the passed page
    /// @param entries         Vector of entries in the page, it will be modified on overlaps
    /// @param addr            Start address of the invalidation
    /// @param addr_end        Non-inclusive end address of the invalidation
    /// @pre invalidation_mutex is locked
    void InvalidatePageEntries(std::vector<Entry*>& entries, VAddr addr, VAddr addr_end);

    /// @brief Removes all references to an entry in the invalidation cache
    /// @param entry Entry to remove from the invalidation cache
    /// @pre invalidation_mutex is locked
    void RemoveEntryFromInvalidationCache(const Entry* entry);

    /// @brief Unmarks an entry from the rasterizer cache
    /// @param entry Entry to unmark from memory
    void UnmarkMemory(Entry* entry);

    /// @brief Create a new shader entry and register it
    std::shared_ptr<const ShaderInfo> MakeShaderInfo(GenericEnvironment& env, VAddr cpu_addr);

    /// Rethrows the error a native program at this address was rejected with, if any.
    void RethrowIfRejected(VAddr addr);
    /// Whether a native program at this address was rejected.
    bool IsRejected(VAddr addr);
    /// Remembers the exception being handled as this address's rejection.
    void RememberRejection(VAddr addr);
    /// Hash of the state task and mesh programs are translated with.
    u64 MeshStateHash() const;

    mutable std::mutex lookup_mutex;
    std::mutex invalidation_mutex;

    ::Common::unordered_map<u64, std::unique_ptr<Entry>> lookup_cache;
    ::Common::unordered_map<u64, std::vector<Entry*>> invalidation_cache;
    std::vector<Entry*> marked_for_removal;

    /// Native programs the lowering rejected, by address, so each draw or dispatch rethrows the
    /// first error instead of lowering again; dropped when guest memory there is written.
    std::mutex rejected_mutex;
    ::Common::unordered_map<u64, std::exception_ptr> rejected_native;
    /// Bounds of every address ever rejected (never shrinks): a quick test for invalidations.
    std::atomic<VAddr> rejected_lowest{~VAddr{}};
    std::atomic<VAddr> rejected_highest{};

    /// Native vertex programs whose direct translation failed, by unique hash: they are lowered
    /// to Maxwell on their next build instead of being rejected again.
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

} // namespace VideoCommon
