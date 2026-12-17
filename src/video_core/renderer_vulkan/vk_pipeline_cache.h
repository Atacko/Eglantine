// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2019 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <thread>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <filesystem>
#include <functional>
#include <future>
#include <unordered_map>
#include <unordered_set>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include "common/container/unordered_map.h"
#include <vector>

#include "common/common_types.h"
#include "common/thread_worker.h"
#include "shader_recompiler/frontend/ir/basic_block.h"
#include "shader_recompiler/frontend/ir/value.h"
#include "shader_recompiler/frontend/maxwell/control_flow.h"
#include "shader_recompiler/host_translate_info.h"
#include "shader_recompiler/object_pool.h"
#include "shader_recompiler/profile.h"
#include "video_core/engines/maxwell_3d.h"
#include "video_core/host1x/gpu_device_memory_manager.h"
#include "video_core/renderer_vulkan/fixed_pipeline_state.h"
#include "video_core/renderer_vulkan/vk_buffer_cache.h"
#include "video_core/renderer_vulkan/vk_compute_pipeline.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_pipeline_library.h"
#include "video_core/renderer_vulkan/vk_texture_cache.h"
#include "video_core/shader_cache.h"
#include "video_core/stage_cache.h"

namespace Core {
class System;
}

namespace Shader::IR {
struct Program;
}

namespace VideoCore {
class ShaderNotify;
}

namespace Vulkan {

using Maxwell = Tegra::Engines::Maxwell3D::Regs;

struct ComputePipelineCacheKey {
    u64 unique_hash;
    u32 shared_memory_size;
    std::array<u32, 3> workgroup_size;

    size_t Hash() const noexcept;

    bool operator==(const ComputePipelineCacheKey& rhs) const noexcept;

    bool operator!=(const ComputePipelineCacheKey& rhs) const noexcept {
        return !operator==(rhs);
    }
};
static_assert(std::has_unique_object_representations_v<ComputePipelineCacheKey>);
static_assert(std::is_trivially_copyable_v<ComputePipelineCacheKey>);
static_assert(std::is_trivially_constructible_v<ComputePipelineCacheKey>);

}

namespace std {

template <>
struct hash<Vulkan::ComputePipelineCacheKey> {
    size_t operator()(const Vulkan::ComputePipelineCacheKey& k) const noexcept {
        return k.Hash();
    }
};

}

namespace Vulkan {

class ComputePipeline;
class DescriptorPool;
class Device;
class EmulatedBindlessTable;
class MemoryAllocator;
class PipelineStatistics;
class RenderPassCache;
class Scheduler;

using VideoCommon::ShaderInfo;

struct ShaderPools {
    void ReleaseContents() {
        flow_block.ReleaseContents();
        block.ReleaseContents();
        inst.ReleaseContents();
    }

    Shader::ObjectPool<Shader::IR::Inst> inst{8192};
    Shader::ObjectPool<Shader::IR::Block> block{32};
    Shader::ObjectPool<Shader::Maxwell::Flow::Block> flow_block{32};
};

struct ComputePipelineVariant {
    std::unique_ptr<ComputePipeline> pipeline;
    std::vector<std::pair<u32, u32>> null_pointer_slots;
    std::vector<u64> null_table_slots;
    std::vector<u64> mapped_pointers;
};

struct ComputePipelineCacheEntry {
    std::unique_ptr<ComputePipeline> pipeline;
    std::unique_ptr<ComputePipeline> pending;
    std::vector<ComputePipelineVariant> alternates;
    std::string failure;
    std::vector<std::pair<u32, u32>> null_pointer_slots;
    std::vector<u64> null_table_slots;
    std::vector<u64> mapped_pointers;
    u32 rebuilds{};
};

class PipelineCache : public VideoCommon::ShaderCache {
public:
    explicit PipelineCache(Tegra::MaxwellDeviceMemoryManager& device_memory_, const Device& device,
                           Scheduler& scheduler, DescriptorPool& descriptor_pool,
                           GuestDescriptorQueue& guest_descriptor_queue,
                           DescriptorBufferRing& descriptor_buffer_ring,
                           RenderPassCache& render_pass_cache, BufferCache& buffer_cache,
                           TextureCache& texture_cache, VideoCore::ShaderNotify& shader_notify_,
                           MemoryAllocator& memory_allocator);
    ~PipelineCache();

    [[nodiscard]] GraphicsPipeline* CurrentGraphicsPipeline(bool is_indexed = false);
    [[nodiscard]] bool IsIndirectResetShader() const;
    [[nodiscard]] u64 Nx2ResolvedEpoch() const noexcept {
        return nx2_resolved_epoch;
    }
    [[nodiscard]] u64 Nx2ResolvedMap() const noexcept {
        return nx2_resolved_map;
    }
    [[nodiscard]] const auto& Nx2CodeRanges() const noexcept {
        return nx2_code_ranges;
    }

    [[nodiscard]] const char* GraphicsMissReason() const noexcept {
        return graphics_miss;
    }

    void TickFrame();

    [[nodiscard]] ComputePipeline* CurrentComputePipeline(u64& native_key);

    void LoadDiskResources(u64 title_id, std::stop_token stop_loading,
                           const VideoCore::DiskResourceLoadCallback& callback);

private:
    [[nodiscard]] GraphicsPipeline* CurrentGraphicsPipelineSlowPath(bool is_indexed);

    [[nodiscard]] GraphicsPipeline* BuiltPipeline(GraphicsPipeline* pipeline,
                                                  bool is_indexed) noexcept;

    void RecordSkippedGeometry(bool is_indexed, const GraphicsPipeline* pipeline) noexcept;
    [[nodiscard]] bool OneTimeColorDraw() noexcept;
    [[nodiscard]] bool ShouldSkipDepthOnlyGeometry(bool is_indexed,
                                                    const GraphicsPipeline& pipeline) noexcept;
    void ClearSkippedGeometryIfDrawn(bool is_indexed) noexcept;

    void DrainReadyDiskPipelines();
    [[nodiscard]] bool CanSkipForDiskReplay() const noexcept;

    [[nodiscard]] bool DeferRuntimeBuild();
    void ChargeRuntimeBuild(std::chrono::steady_clock::time_point begin);

    [[nodiscard]] bool CanSkipDraw() noexcept;

    bool BuildNewGraphicsPipeline(bool is_indexed);

    std::unique_ptr<GraphicsPipeline> CreateGraphicsPipeline();

    using GraphicsEnvironmentArray =
        std::array<VideoCommon::GraphicsEnvironment, Maxwell::MaxShaderProgram>;

    struct TranslatedGraphicsPipeline {
        GraphicsPipelineCacheKey key;
        std::unique_ptr<GraphicsPipeline> pipeline;
        GraphicsEnvironmentArray envs;
        std::chrono::steady_clock::duration time{};
        std::chrono::steady_clock::duration latency{};
    };

    struct PendingGraphicsTranslation {
        std::atomic_bool claimed{};
        GraphicsEnvironmentArray envs;
        std::promise<void> done;
        std::chrono::steady_clock::time_point queued_at;
    };
    struct QueuedGraphicsTranslation {
        std::shared_future<void> done;
        std::shared_ptr<PendingGraphicsTranslation> task;
    };

    [[nodiscard]] bool CanTranslateAsynchronously();
    [[nodiscard]] bool CanQueueGraphicsTranslation();

    std::optional<std::shared_future<void>> QueueGraphicsTranslation();

    bool WaitForGraphicsTranslation(const std::shared_future<void>& done);

    void FinishGraphicsTranslation(const QueuedGraphicsTranslation& queued);

    void TranslateGraphicsPipeline(const GraphicsPipelineCacheKey& key,
                                   GraphicsEnvironmentArray envs, std::promise<void> done,
                                   std::chrono::steady_clock::time_point queued_at);

    void AdoptTranslatedGraphicsPipelines();

    void StoreGraphicsPipeline(const GraphicsPipelineCacheKey& key, GraphicsEnvironmentArray envs,
                               bool is_mesh);

    [[nodiscard]] VkResult FindOrMakeShaderSet(
        const std::array<std::vector<u32>, Maxwell::MaxShaderStage>& code,
        std::shared_ptr<const GraphicsShaderSet>& output);

    std::unique_ptr<GraphicsPipeline> CreateGraphicsPipeline(
        ShaderPools& pools, const GraphicsPipelineCacheKey& key,
        std::span<Shader::Environment* const> envs, PipelineStatistics* statistics,
        bool build_in_parallel, bool native_turing = false, bool parallel_stages = false,
        bool new_pipeline = false);

    void RunInParallel(size_t count, const std::function<void(size_t)>& task);

    [[nodiscard]] bool StaleNullPointerSlot(const ComputePipelineCacheEntry& entry) const;

    ComputePipelineCacheEntry CreateComputePipeline(const ComputePipelineCacheKey& key,
                                                    const ShaderInfo* shader,
                                                    std::span<const u64> keep_pointers = {});

    ComputePipelineCacheEntry CreateComputePipeline(ShaderPools& pools,
                                                    const ComputePipelineCacheKey& key,
                                                    Shader::Environment& env,
                                                    PipelineStatistics* statistics,
                                                    bool build_in_parallel);

    void SerializeVulkanPipelineCache(const std::filesystem::path& filename,
                                      const vk::PipelineCache& pipeline_cache, u32 cache_version);

    vk::PipelineCache LoadVulkanPipelineCache(const std::filesystem::path& filename,
                                              u32 expected_cache_version);

    void QueueVulkanPipelineCacheFlush();

    const Device& device;
    Scheduler& scheduler;
    DescriptorPool& descriptor_pool;
    GuestDescriptorQueue& guest_descriptor_queue;
    DescriptorBufferRing& descriptor_buffer_ring;
    RenderPassCache& render_pass_cache;
    BufferCache& buffer_cache;
    TextureCache& texture_cache;
    VideoCore::ShaderNotify& shader_notify;
    bool use_asynchronous_shaders{};
    bool use_vulkan_pipeline_cache{};
    bool vulkan_pipeline_cache_found{};

    GraphicsPipelineCacheKey graphics_key{};
    GraphicsPipeline* current_pipeline{};
    Tegra::Engines::Maxwell3D* graphics_key_engine{};
    u64 graphics_key_memory{};
    u64 graphics_key_map{};
    u64 graphics_key_invalidation{};
    Maxwell::PrimitiveTopology graphics_key_topology{};
    Tegra::Engines::Maxwell3D::EngineHint graphics_key_hint{};
    bool graphics_key_squashed_blend{};
    bool graphics_key_current{};
    mutable const char* graphics_miss{"no-pipeline"};

    void EvictUnusedPipelines();

public:
    void EvictPipelinesUsing(std::span<const u64> unique_hashes);

private:
    u64 frame_count{};
    std::atomic<std::thread::id> draw_thread{};
    std::deque<std::pair<u64, std::unique_ptr<GraphicsPipeline>>> evicted_pipelines;
    std::unordered_set<u64> used_and_evicted;
    std::unordered_set<u64> evicted_keys;

    ::Common::unordered_map<ComputePipelineCacheKey, ComputePipelineCacheEntry> compute_cache;
    std::deque<std::pair<u64, std::unique_ptr<ComputePipeline>>> retired_compute_pipelines;
    ::Common::unordered_map<GraphicsPipelineCacheKey, std::unique_ptr<GraphicsPipeline>> graphics_cache;

    static constexpr size_t ComputeFastCacheSize = 64;
    struct ComputeFastCacheEntry {
        ComputePipelineCacheKey key{};
        ComputePipeline* pipeline{};
    };
    std::array<ComputeFastCacheEntry, ComputeFastCacheSize> compute_fast_cache{};

    static constexpr size_t GraphicsFastCacheSize = 256;
    std::array<GraphicsPipeline*, GraphicsFastCacheSize> graphics_fast_cache{};
    u64 graphics_fast_mismatches{};

    ShaderPools main_pools;

    Shader::Profile profile;
    Shader::HostTranslateInfo host_info;
    VideoCommon::StageCache stage_cache;

    std::unique_ptr<GraphicsPipelineLibraryCache> library_cache;
    std::unique_ptr<EmulatedBindlessTable> bindless_table;
    PipelineLayoutCache layout_cache;
    std::filesystem::path layouts_filename;
    void LoadPipelineLayouts();
    void SavePipelineLayouts();
    std::unique_ptr<Common::ThreadWorker> library_part_workers;
    struct ShaderSetEntry {
        std::array<u64, Maxwell::MaxShaderStage> hashes{};
        std::array<size_t, Maxwell::MaxShaderStage> sizes{};
        std::weak_ptr<GraphicsShaderSet> set;
    };
    std::mutex shader_sets_mutex;
    std::unordered_map<u64, ShaderSetEntry> shader_sets;

    std::filesystem::path pipeline_cache_filename;
    std::filesystem::path mesh_pipeline_cache_filename;

    std::unordered_set<u64> disk_pipelines;
    std::unordered_map<u64, u8> used_pipelines;
    std::unordered_set<const GraphicsPipeline*> used_this_session;
    std::filesystem::path used_pipelines_filename;
    std::chrono::steady_clock::time_point used_pipelines_saved{};
    u64 build_budget_frame{~u64{}};
    std::chrono::steady_clock::duration build_budget_spent{};
    std::chrono::steady_clock::duration build_budget{};
    u64 deferred_builds{};
    u64 over_budget_small{};
    u64 over_budget_mesh{};
    void SaveUsedPipelines();

    static constexpr size_t SkippedGeometryTableSize = 256;
    struct SkippedGeometryEntry {
        u64 key{};
        u64 frame{};
        const GraphicsPipeline* pipeline{};
    };
    std::array<SkippedGeometryEntry, SkippedGeometryTableSize> skipped_geometry{};
    u64 last_skipped_geometry_frame{~u64{}};

    static constexpr size_t DeferredCandidateSlots = 64;
    struct DeferredCandidate {
        u64 key_hash{};
        u32 draws{};
        bool is_gbuffer{};
    };
    std::array<DeferredCandidate, DeferredCandidateSlots> deferred_candidates{};
    size_t deferred_candidate_count{};
    static constexpr size_t PriorityBuildKeySlots = 16;
    std::array<u64, PriorityBuildKeySlots> priority_build_keys{};
    size_t priority_build_key_count{};

    std::filesystem::path vulkan_pipeline_cache_filename;
    vk::PipelineCache vulkan_pipeline_cache;
    size_t pipelines_since_flush{};
    std::chrono::steady_clock::time_point last_flush{};
    std::atomic<size_t> last_cache_size{};
    std::atomic_bool flush_in_flight{};

    ::Common::unordered_map<GraphicsPipelineCacheKey, std::vector<VideoCommon::FileEnvironment>>
        skipped_disk_envs;
    std::unordered_set<u64> in_flight_disk_replays;
    std::mutex ready_disk_pipelines_mutex;
    std::vector<std::pair<GraphicsPipelineCacheKey, std::unique_ptr<GraphicsPipeline>>>
        ready_disk_pipelines;
    std::atomic_bool ready_disk_pipelines_pending{};
    u64 disk_replayed_count{};

    Common::ThreadWorker workers;
    Common::ThreadWorker disk_replay_workers;
    Common::ThreadWorker serialization_thread;
    DynamicFeatures dynamic_features;

    std::unique_ptr<GraphicsPipeline> TakeBackgroundPipeline(const GraphicsPipelineCacheKey& key);
    void BuildBackgroundPipeline(const GraphicsPipelineCacheKey& key,
                                 std::optional<std::vector<VideoCommon::FileEnvironment>> envs);
    void StopBackgroundPipelines();
    void EndPipelineBuildsForCacheRead();
    std::mutex background_mutex;
    std::unordered_map<GraphicsPipelineCacheKey, std::unique_ptr<GraphicsPipeline>> background_ready;
    std::unordered_set<GraphicsPipelineCacheKey> background_claimed;
    std::unordered_set<GraphicsPipelineCacheKey> background_building;
    std::atomic<s64> background_paused_us{};
    std::atomic_bool background_active{};
    std::atomic_bool background_stop{};
    std::atomic<size_t> background_left{};
    size_t background_taken{};
    std::chrono::steady_clock::time_point background_start{};
    std::unique_ptr<Common::ThreadWorker> background_workers;

    void StartShaderPrecache(u64 title_id);
    void StopShaderPrecache();
    bool RuntimeBuildsBusy(bool count_background) const;
    void WaitForIdleRuntimeBuilds(const std::atomic_bool& stop, bool count_background,
                                  std::atomic<s64>& paused_us) const;
    void ClaimPrecacheProgram(const ComputePipelineCacheKey& key);
    enum class PrecacheState : u8 { Queued, Building, Done, Claimed };
    std::unordered_map<ComputePipelineCacheKey, std::atomic<PrecacheState>> precache_states;
    std::mutex precache_mutex;
    std::condition_variable precache_condvar;
    std::atomic<size_t> precache_claimed{};
    std::atomic<size_t> precache_waited{};
    std::atomic<s64> precache_paused_us{};
    std::atomic<s64> last_runtime_build{};
    std::atomic_bool precache_stop{};
    std::atomic<size_t> precache_left{};
    std::atomic<size_t> precache_built{};
    std::chrono::steady_clock::time_point precache_start{};
    std::unordered_set<u64> precache_keys;
    size_t new_compute_pipelines{};
    size_t precached_compute_pipelines{};
    std::unique_ptr<Common::ThreadWorker> precache_workers;

    std::chrono::microseconds translation_wait{};
    std::chrono::microseconds translation_frame_budget{};
    std::chrono::microseconds translation_frame_left{};
    u64 translation_frame{};
    size_t num_translation_threads{};
    ::Common::unordered_map<GraphicsPipelineCacheKey, QueuedGraphicsTranslation> translating_graphics;
    std::mutex translated_mutex;
    std::vector<TranslatedGraphicsPipeline> translated_graphics;
    std::atomic<size_t> num_translated{};
    std::atomic<u64> parallel_stage_pipelines{};
    std::unique_ptr<Common::ThreadWorker> translation_workers;
};

}
