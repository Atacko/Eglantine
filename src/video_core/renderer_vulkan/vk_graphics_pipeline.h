// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

#include "common/thread_worker.h"
#include "shader_recompiler/shader_info.h"
#include "video_core/engines/maxwell_3d.h"
#include "video_core/shader_handle_program.h"
#include "video_core/renderer_vulkan/fixed_pipeline_state.h"
#include "video_core/renderer_vulkan/pipeline_helper.h"
#include "video_core/renderer_vulkan/vk_buffer_cache.h"
#include "video_core/renderer_vulkan/vk_descriptor_buffer.h"
#include "video_core/renderer_vulkan/vk_descriptor_pool.h"
#include "video_core/renderer_vulkan/vk_texture_cache.h"
#include "video_core/renderer_vulkan/vk_update_descriptor.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace VideoCore {
class ShaderNotify;
}

namespace Vulkan {

class EmulatedBindlessTable;

struct GraphicsPipelineCacheKey {
    std::array<u64, 6> unique_hashes;
    FixedPipelineState state;

    size_t Hash() const noexcept;

    bool operator==(const GraphicsPipelineCacheKey& rhs) const noexcept;

    bool operator!=(const GraphicsPipelineCacheKey& rhs) const noexcept {
        return !operator==(rhs);
    }

    size_t Size() const noexcept {
        return sizeof(unique_hashes) + state.Size();
    }
};
static_assert(std::has_unique_object_representations_v<GraphicsPipelineCacheKey>);
static_assert(std::is_trivially_copyable_v<GraphicsPipelineCacheKey>);
static_assert(std::is_trivially_constructible_v<GraphicsPipelineCacheKey>);

}

namespace std {
template <>
struct hash<Vulkan::GraphicsPipelineCacheKey> {
    size_t operator()(const Vulkan::GraphicsPipelineCacheKey& k) const noexcept {
        return k.Hash();
    }
};
}

namespace Vulkan {

class Device;
class PipelineStatistics;
class RenderPassCache;
class RescalingPushConstant;
class RenderAreaPushConstant;
class Scheduler;

class GraphicsPipelineLibraryCache;

struct GraphicsShaderSet {
    std::array<vk::ShaderModule, Tegra::Engines::Maxwell3D::Regs::MaxShaderStage> modules;
    mutable std::atomic<u32> pipelines{0};
};

struct MeshEmulationSetup {
    std::vector<u32> vertex_spirv;
    u32 output_binding{};
    u32 block_words{};
    u32 max_primitives{};
    u32 primitive_vertices{3};
    bool has_task{};
    u32 mesh_stage{};
    u32 payload_stride{};
    u32 payload_binding{};
    u32 offsets_binding{};
    u32 args_binding{};
    std::vector<u32> distribution_spirv;
    u32 max_vertices{};
    u32 vertex_lines{};
    std::array<u32, 4> position_lines{~0U, ~0U, ~0U, ~0U};
};

class GraphicsPipeline {
    static constexpr size_t NUM_STAGES = Tegra::Engines::Maxwell3D::Regs::MaxShaderStage;

public:
    explicit GraphicsPipeline(
        Scheduler& scheduler, BufferCache& buffer_cache, TextureCache& texture_cache,
        vk::PipelineCache& pipeline_cache, VideoCore::ShaderNotify* shader_notify,
        const Device& device, DescriptorPool& descriptor_pool,
        GuestDescriptorQueue& guest_descriptor_queue,
        DescriptorBufferRing& descriptor_buffer_ring, Common::ThreadWorker* worker_thread,
        PipelineStatistics* pipeline_statistics, RenderPassCache& render_pass_cache,
        const GraphicsPipelineCacheKey& key, std::array<vk::ShaderModule, NUM_STAGES> stages,
        const std::array<const Shader::Info*, NUM_STAGES>& infos,
        std::function<std::array<vk::ShaderModule, NUM_STAGES>()> emit_stages = {},
        std::optional<MeshEmulationSetup> mesh_emulation = std::nullopt,
        std::shared_ptr<const GraphicsShaderSet> shader_set = {},
        GraphicsPipelineLibraryCache* library_cache = nullptr,
        Common::ThreadWorker* library_part_workers = nullptr,
        PipelineLayoutCache* layout_cache = nullptr, bool fill_library_parts = false,
        EmulatedBindlessTable* bindless_table = nullptr);
    ~GraphicsPipeline();

    bool HasDynamicVertexInput() const noexcept { return key.state.dynamic_vertex_input; }

    [[nodiscard]] const Framebuffer* DrawFramebuffer() const;
    const std::array<u64, 6>& ShaderHashes() const noexcept {
        return key.unique_hashes;
    }

    struct SampledImage {
        u32 stage;
        u32 tic;
        VideoCommon::ImageViewId id;
        VideoCommon::SamplerId sampler;
    };

    std::span<const SampledImage> SampledImages() const noexcept {
        return sampled_images;
    }

    bool SupportsAlphaToCoverage() const noexcept {
        return fragment_has_color0_output;
    }

    bool SupportsAlphaToOne() const noexcept {
        return fragment_has_color0_output;
    }

    bool SelectsViewport() const noexcept {
        return selects_viewport;
    }

    VkColorComponentFlags ColorOutputMask(size_t render_target) const noexcept {
        return (color_output_mask >> (render_target * 4)) & 0xF;
    }

    u32 ColorOutputMask() const noexcept {
        return color_output_mask;
    }

    bool UsesExtendedDynamicState() const noexcept {
        return key.state.extended_dynamic_state != 0;
    }

    [[nodiscard]] bool IsMeshPipeline() const noexcept {
        return stage_infos[0].is_task || stage_infos[0].is_mesh;
    }
    [[nodiscard]] bool Nx2MayWriteMemory() const noexcept;

    [[nodiscard]] bool IsEmulatedMesh() const noexcept {
        return mesh_emulation.has_value();
    }

    [[nodiscard]] u64 MeshEmulationBlockBytes() const noexcept {
        return mesh_emulation ? u64{mesh_emulation->block_words} * 4 : 0;
    }

    [[nodiscard]] u32 MeshEmulationVerticesPerGroup() const noexcept {
        return mesh_emulation ? mesh_emulation->max_primitives * mesh_emulation->primitive_vertices
                              : 0;
    }

    [[nodiscard]] const MeshEmulationSetup* MeshEmulation() const noexcept {
        return mesh_emulation ? &*mesh_emulation : nullptr;
    }

    void SetMeshEmulationOutput(VkBuffer buffer, VkDeviceSize offset, VkDeviceSize size,
                                u32 groups) noexcept {
        mesh_output_buffer = buffer;
        mesh_output_offset = offset;
        mesh_output_size = size;
        mesh_groups = groups;
    }

    struct MeshEmulationBuffer {
        VkBuffer buffer{};
        VkDeviceSize offset{};
        VkDeviceSize size{};
    };
    void SetMeshEmulationTaskBuffers(const MeshEmulationBuffer& payload,
                                     const MeshEmulationBuffer& offsets,
                                     const MeshEmulationBuffer& args,
                                     const MeshEmulationBuffer& counter,
                                     u32 capacity_words) noexcept {
        mesh_task_buffers = {payload, offsets, args, counter};
        mesh_capacity = capacity_words;
    }

    [[nodiscard]] bool MeshEmulationHasTask() const noexcept {
        return mesh_emulation && mesh_emulation->has_task;
    }

    [[nodiscard]] u32 MeshEmulationPayloadStride() const noexcept {
        return mesh_emulation ? mesh_emulation->payload_stride : 0;
    }
    GraphicsPipeline& operator=(GraphicsPipeline&&) noexcept = delete;
    GraphicsPipeline(GraphicsPipeline&&) noexcept = delete;

    GraphicsPipeline& operator=(const GraphicsPipeline&) = delete;
    GraphicsPipeline(const GraphicsPipeline&) = delete;

    void AddTransition(GraphicsPipeline* transition);

    bool Configure(bool is_indexed, bool use_generated_indices) {
        return !IsRejected() && configure_func(this, is_indexed, use_generated_indices);
    }

    [[nodiscard]] GraphicsPipeline* Next(const GraphicsPipelineCacheKey& current_key) noexcept;

    void MarkUsed(u64 frame) noexcept {
        last_use_frame = frame;
    }

    [[nodiscard]] u64 LastUse() const noexcept {
        return last_use_frame;
    }

    [[nodiscard]] const GraphicsPipelineCacheKey& Key() const noexcept {
        return key;
    }

    void ClearTransitions() noexcept {
        transition_keys.clear();
        transitions.clear();
    }

    [[nodiscard]] bool IsBuilt() const noexcept {
        return is_built.load(std::memory_order::acquire);
    }

    [[nodiscard]] bool IsRejected() const noexcept {
        return IsBuilt() && !pipeline;
    }

    [[nodiscard]] bool WritesStorage() const noexcept {
        return writes_storage;
    }

    [[nodiscard]] bool WritesImages() const noexcept {
        return writes_images;
    }

    [[nodiscard]] bool TakesDeltaDraws() const noexcept {
        return delta_blocker == DeltaBlocker::None && delta_views_valid &&
               depth_feedback == VideoCommon::DepthFeedback::None;
    }

    enum class DeltaBlocker : u8 {
        None,
        WritesImages,
        Mesh,
        ComputedHandles,
        NotConfigured,
        Count,
    };
    [[nodiscard]] DeltaBlocker DeltaDrawBlocker() const noexcept {
        return delta_blocker != DeltaBlocker::None ? delta_blocker
               : delta_views_valid                 ? DeltaBlocker::None
                                                   : DeltaBlocker::NotConfigured;
    }

    [[nodiscard]] const std::array<u32, NUM_STAGES>& HandleConstantBuffers() const noexcept {
        return handle_constant_buffers;
    }

    bool ValidateDeltaHandles(Tegra::Engines::Maxwell3D& maxwell3d, Tegra::MemoryManager& memory);
    [[nodiscard]] bool DeltaHandleWordsValidated() const noexcept {
        return delta_handle_words_ready;
    }

    bool ConfigureDelta(bool is_indexed);

    void CaptureNextDelta(bool verify) noexcept {
        capture_delta = true;
        verify_delta = verify;
    }
    [[nodiscard]] bool DeltaMismatch() const noexcept {
        return delta_mismatch;
    }

    [[nodiscard]] VkPipeline Handle() const noexcept {
        return is_built.load(std::memory_order::acquire) ? *pipeline : VK_NULL_HANDLE;
    }

    [[nodiscard]] bool LinkedFromParts() const noexcept {
        return is_built.load(std::memory_order::acquire) && linked_from_parts;
    }

    struct StageDebug {
        struct Read {
            u8 kind;
            u32 a, b, c;
            u64 value;
        };
        u64 spirv_hash{};
        u8 source{};
        std::vector<Read> reads;
    };

    void SetStageDebug(std::array<StageDebug, NUM_STAGES> stage_debug_) {
        stage_debug = std::move(stage_debug_);
    }

    void SetDepthFeedback(VideoCommon::DepthFeedback feedback) {
        depth_feedback = feedback;
    }

    [[nodiscard]] std::string StageDebugJson() const;

    template <typename Spec>
    static auto MakeConfigureSpecFunc() {
        return [](GraphicsPipeline* pl, bool is_indexed, bool use_generated_indices) {
            return pl->ConfigureImpl<Spec>(is_indexed, use_generated_indices);
        };
    }

    void SetEngine(Tegra::Engines::Maxwell3D* maxwell3d_, Tegra::MemoryManager* gpu_memory_) {
        maxwell3d = maxwell3d_;
        gpu_memory = gpu_memory_;
    }

private:
    void RunBuild();

    template <typename Spec>
    bool ConfigureImpl(bool is_indexed, bool use_generated_indices);

    bool ConfigureDraw(const RescalingPushConstant& rescaling,
                       const RenderAreaPushConstant& render_are, bool is_indexed);

    void MakePipeline(VkRenderPass render_pass, bool parts_only = false);

    void QueueLibraryParts(RenderPassCache& render_pass_cache);

    void Validate();

    const GraphicsPipelineCacheKey key;
    const size_t transition_hash{key.Hash()};
    Tegra::Engines::Maxwell3D* maxwell3d;
    Tegra::MemoryManager* gpu_memory;
    const Device& device;
    TextureCache& texture_cache;
    BufferCache& buffer_cache;
    vk::PipelineCache& pipeline_cache;
    Scheduler& scheduler;
    GuestDescriptorQueue& guest_descriptor_queue;
    DescriptorBufferRing& descriptor_buffer_ring;

    bool (*configure_func)(GraphicsPipeline*, bool, bool){};

    std::vector<GraphicsPipelineCacheKey> transition_keys;
    std::vector<GraphicsPipeline*> transitions;
    std::array<size_t, 16> transition_hashes{};
    u64 last_use_frame{};

    std::array<vk::ShaderModule, NUM_STAGES> spv_modules;
    std::array<VkShaderModule, NUM_STAGES> modules{};
    std::shared_ptr<const GraphicsShaderSet> shader_set;
    GraphicsPipelineLibraryCache* library_cache{};
    EmulatedBindlessTable* bindless_table{};
    Common::ThreadWorker* library_part_workers{};
    Common::ThreadWorker* build_workers{};
    bool fill_library_parts{};
    bool compiled_whole_for_library{};
    bool linked_from_parts{};
    std::array<StageDebug, NUM_STAGES> stage_debug{};
    struct LibraryPartsTask {
        std::mutex mutex;
        bool cancelled{};
    };
    std::shared_ptr<LibraryPartsTask> library_parts_task;

    std::array<Shader::Info, NUM_STAGES> stage_infos;
    VideoCommon::DepthFeedback depth_feedback{};
    std::array<std::vector<VideoCommon::TextureHandleCache>, NUM_STAGES> handle_caches;
    VideoCommon::SampledBindingMemo sampled_bindings;
    bool direct_sampled_bindings{};
    u8 sampled_binding_misses{};
    std::array<u32, 5> enabled_uniform_buffer_masks{};
    VideoCommon::UniformBufferSizes uniform_buffer_sizes{};
    u64 nx2_skip_contents{};
    bool nx2_skip_seen{};
    u32 num_descriptor_entries{};
    size_t num_image_elements{};
    std::vector<SampledImage> sampled_images;
    u32 num_textures{};
    bool fragment_has_color0_output{};
    bool selects_viewport{};
    u8 color_slots{};
    u32 color_output_mask{};
    bool writes_storage{};
    bool writes_images{};

    DeltaBlocker delta_blocker{};
    bool delta_views_valid{};
    bool capture_delta{};
    bool verify_delta{};
    bool delta_mismatch{};
    std::array<bool, NUM_STAGES> configured_stages{};
    std::array<u32, NUM_STAGES> handle_constant_buffers{};
    struct DeltaHandleWord {
        const u8* ptr;
        u32 value;
    };
    std::vector<DeltaHandleWord> delta_handle_words;
    std::array<std::vector<u32>, NUM_STAGES> delta_handle_programs;
    std::array<std::vector<u32>, NUM_STAGES> delta_handle_program_values;
    bool delta_handle_words_ready{};
    u64 delta_handle_shim{};
    std::vector<VideoCommon::ImageViewInOut> delta_views;
    std::vector<VideoCommon::SamplerId> delta_samplers;
    std::vector<VideoCommon::ImageViewInOut> delta_draw_views;
    bool has_render_area_push_constants{};

    std::shared_ptr<const PipelineLayouts> layouts;
    VkDescriptorSetLayout descriptor_set_layout{};
    DescriptorAllocator descriptor_allocator;
    VkPipelineLayout pipeline_layout{};
    VkDescriptorUpdateTemplate descriptor_update_template{};
    vk::Pipeline pipeline;

    DescriptorBufferLayout descriptor_buffer_layout;
    std::vector<DescriptorUpdateEntry> last_descriptor_payload;
    std::vector<u8> last_descriptor_bytes;
    VkDeviceSize last_bound_descriptor_offset{};
    u32 last_bound_descriptor_chunk{};
    VkDeviceSize last_descriptor_buffer_offset{};
    u32 last_descriptor_buffer_chunk{};
    u64 last_descriptor_buffer_generation{};
    std::array<u32, 6> last_rescaling_words{};
    std::array<u32, 4> last_rectangle_words{};
    bool has_pushed_rescaling{false};
    u64 last_configure_recording_epoch{~u64{0}};
    std::array<f32, 4> last_render_area_words{};
    bool last_uses_render_area{};

    std::function<void()> build_task;
    std::atomic_bool build_claimed{false};
    std::condition_variable build_condvar;
    std::mutex build_mutex;
    std::atomic_bool is_built{false};
    bool uses_push_descriptor{false};
    bool uses_descriptor_buffer{false};

    std::optional<MeshEmulationSetup> mesh_emulation;
    vk::ShaderModule mesh_vertex_module;
    vk::Pipeline mesh_compute_pipeline;
    VkBuffer mesh_output_buffer{};
    VkDeviceSize mesh_output_offset{};
    VkDeviceSize mesh_output_size{};
    u32 mesh_groups{};
    vk::Pipeline task_compute_pipeline;
    vk::ShaderModule distribution_module;
    vk::DescriptorSetLayout distribution_set_layout;
    vk::PipelineLayout distribution_layout;
    vk::Pipeline distribution_pipeline;
    DescriptorAllocator distribution_allocator;
    std::array<MeshEmulationBuffer, 4> mesh_task_buffers{};
    u32 mesh_capacity{};

};

}
