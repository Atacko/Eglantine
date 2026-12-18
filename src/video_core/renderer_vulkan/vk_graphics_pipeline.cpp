// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <span>

#include <boost/container/small_vector.hpp>
#include <fmt/format.h>

#include "video_core/renderer_vulkan/pipeline_helper.h"

#include "common/bit_field.h"
#include "common/cityhash.h"
#include "common/logging.h"
#include "common/scope_exit.h"
#include "video_core/memory_manager.h"
#include "video_core/renderer_vulkan/maxwell_to_vk.h"
#include "video_core/renderer_vulkan/pipeline_statistics.h"
#include "video_core/renderer_vulkan/vk_buffer_cache.h"
#include "video_core/renderer_vulkan/vk_driver_build_report.h"
#include "video_core/renderer_vulkan/vk_frame_dump.h"
#include "video_core/nx2_resource_trace.h"
#include "video_core/nx2_draw_stats.h"
#include "shader_recompiler/bindless_table.h"
#include "video_core/renderer_vulkan/vk_bindless_table.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_pipeline_library.h"
#include "video_core/renderer_vulkan/vk_render_pass_cache.h"
#include "video_core/vulkan_common/vk_enum_string_helper.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include "video_core/renderer_vulkan/vk_texture_cache.h"
#include "video_core/renderer_vulkan/vk_update_descriptor.h"
#include "video_core/nx2_perf.h"
#include "video_core/shader_handle_program.h"
#include "video_core/shader_notify.h"
#include "video_core/texture_cache/texture_cache.h"
#include "video_core/vulkan_common/vulkan_device.h"
#include "video_core/gpu_logging/gpu_logging.h"
#include "common/settings.h"
#include "video_core/nx2_profile.h"

#if defined(__clang__) && defined(NDEBUG)
#define LAMBDA_FORCEINLINE __attribute__((always_inline))
#elif defined(_MSC_VER) && defined(NDEBUG)
#define LAMBDA_FORCEINLINE [[msvc::forceinline]]
#else
#define LAMBDA_FORCEINLINE
#endif

namespace Vulkan {
namespace {
using boost::container::small_vector;
using Shader::ImageBufferDescriptor;
using Shader::Backend::SPIRV::RENDERAREA_LAYOUT_OFFSET;
using Shader::Backend::SPIRV::RESCALING_LAYOUT_DOWN_FACTOR_OFFSET;
using Shader::Backend::SPIRV::RESCALING_LAYOUT_WORDS_OFFSET;
using Tegra::Texture::TexturePair;
using VideoCore::Surface::PixelFormat;
using VideoCore::Surface::PixelFormatFromDepthFormat;
using VideoCore::Surface::PixelFormatFromRenderTargetFormat;

constexpr size_t NUM_STAGES = Maxwell::MaxShaderStage;

VkShaderStageFlagBits StageFlag(const Shader::Info& info, VkShaderStageFlagBits slot_stage) {
    if (info.is_task) {
        return VK_SHADER_STAGE_TASK_BIT_EXT;
    }
    if (info.is_mesh) {
        return VK_SHADER_STAGE_MESH_BIT_EXT;
    }
    return slot_stage;
}

DescriptorLayoutBuilder MakeBuilder(const Device& device, std::span<const Shader::Info> infos,
                                    const std::optional<MeshEmulationSetup>& mesh_emulation = {}) {
    DescriptorLayoutBuilder builder{device};
    if (mesh_emulation) {
        builder.EnableMeshEmulation();
    }
    for (size_t index = 0; index < infos.size(); ++index) {
        static constexpr std::array stages{
            VK_SHADER_STAGE_VERTEX_BIT,
            VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT,
            VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT,
            VK_SHADER_STAGE_GEOMETRY_BIT,
            VK_SHADER_STAGE_FRAGMENT_BIT,
        };
        const bool emulated{infos[index].is_mesh || infos[index].is_task};
        const VkShaderStageFlags stage{
            mesh_emulation && emulated
                ? static_cast<VkShaderStageFlags>(VK_SHADER_STAGE_COMPUTE_BIT)
                : static_cast<VkShaderStageFlags>(StageFlag(infos[index], stages.at(index)))};
        builder.Add(infos[index], stage);
    }
    if (mesh_emulation) {
        builder.AddMeshEmulationOutput(mesh_emulation->output_binding);
        if (mesh_emulation->has_task) {
            builder.AddMeshEmulationOutput(mesh_emulation->payload_binding);
            builder.AddMeshEmulationOutput(mesh_emulation->offsets_binding);
            builder.AddMeshEmulationOutput(mesh_emulation->args_binding);
        }
    }
    return builder;
}

template <class StencilFace>
VkStencilOpState GetStencilFaceState(const StencilFace& face) {
    return {
        .failOp = MaxwellToVK::StencilOp(face.ActionStencilFail()),
        .passOp = MaxwellToVK::StencilOp(face.ActionDepthPass()),
        .depthFailOp = MaxwellToVK::StencilOp(face.ActionDepthFail()),
        .compareOp = MaxwellToVK::ComparisonOp(face.TestFunc()),
        .compareMask = 0,
        .writeMask = 0,
        .reference = 0,
    };
}

bool SupportsPrimitiveRestart(VkPrimitiveTopology topology) {
    static constexpr std::array unsupported_topologies{
        VK_PRIMITIVE_TOPOLOGY_POINT_LIST,
        VK_PRIMITIVE_TOPOLOGY_LINE_LIST,
        VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
        VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY,
        VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY,
        VK_PRIMITIVE_TOPOLOGY_PATCH_LIST,
    };
    return std::ranges::find(unsupported_topologies, topology) == unsupported_topologies.end();
}

bool IsLine(VkPrimitiveTopology topology) {
    static constexpr std::array line_topologies{
        VK_PRIMITIVE_TOPOLOGY_LINE_LIST, VK_PRIMITIVE_TOPOLOGY_LINE_STRIP,
    };
    return std::ranges::find(line_topologies, topology) != line_topologies.end();
}

VkViewportSwizzleNV UnpackViewportSwizzle(u16 swizzle) {
    union Swizzle {
        u32 raw;
        BitField<0, 3, Maxwell::ViewportSwizzle> x;
        BitField<4, 3, Maxwell::ViewportSwizzle> y;
        BitField<8, 3, Maxwell::ViewportSwizzle> z;
        BitField<12, 3, Maxwell::ViewportSwizzle> w;
    };
    const Swizzle unpacked{swizzle};
    return VkViewportSwizzleNV{
        .x = MaxwellToVK::ViewportSwizzle(unpacked.x),
        .y = MaxwellToVK::ViewportSwizzle(unpacked.y),
        .z = MaxwellToVK::ViewportSwizzle(unpacked.z),
        .w = MaxwellToVK::ViewportSwizzle(unpacked.w),
    };
}

PixelFormat DecodeFormat(u8 encoded_format) {
    const auto format{static_cast<Tegra::RenderTargetFormat>(encoded_format)};
    if (format == Tegra::RenderTargetFormat::NONE) {
        return PixelFormat::Invalid;
    }
    return PixelFormatFromRenderTargetFormat(format);
}

RenderPassKey MakeRenderPassKey(const FixedPipelineState& state, const Device& device) {
    RenderPassKey key{};
    std::ranges::transform(state.color_formats, key.color_formats.begin(), DecodeFormat);
    if (state.depth_enabled != 0) {
        const auto depth_format{static_cast<Tegra::DepthFormat>(state.depth_format.Value())};
        key.depth_format = PixelFormatFromDepthFormat(depth_format);
    } else {
        key.depth_format = PixelFormat::Invalid;
    }
    key.samples = MaxwellToVK::MsaaMode(state.msaa_mode);
    const bool has_color = std::ranges::any_of(key.color_formats, [](PixelFormat format) {
        return format != PixelFormat::Invalid;
    });
    if (state.depth_enabled) {
        const auto raster_mode = MaxwellToVK::RasterSampleMode(device, state.msaa_mode,
                                                              state.coverage_raster_mode, true);
        const auto depth_samples = MaxwellToVK::MsaaMode(raster_mode);
        if (!has_color) {
            key.samples = depth_samples;
        } else if (depth_samples != key.samples) {
            key.depth_samples = depth_samples;
        }
    }
    key.resolve_color =
        key.samples != VK_SAMPLE_COUNT_1_BIT && has_color && device.IsTiler();
    return key;
}

size_t NumAttachments(const FixedPipelineState& state) {
    size_t num{};
    for (size_t index = 0; index < Maxwell::NumRenderTargets; ++index) {
        const auto format{static_cast<Tegra::RenderTargetFormat>(state.color_formats[index])};
        if (format != Tegra::RenderTargetFormat::NONE) {
            num = index + 1;
        }
    }
    return num;
}

template <typename Spec>
bool Passes(const std::array<VkShaderModule, NUM_STAGES>& modules,
            const std::array<Shader::Info, NUM_STAGES>& stage_infos) {
    for (size_t stage = 0; stage < NUM_STAGES; ++stage) {
        if (!Spec::enabled_stages[stage] && modules[stage]) {
            return false;
        }
        const auto& info{stage_infos[stage]};
        if constexpr (!Spec::has_storage_buffers) {
            if (!info.storage_buffers_descriptors.empty()) {
                return false;
            }
        }
        if constexpr (!Spec::has_texture_buffers) {
            if (!info.texture_buffer_descriptors.empty()) {
                return false;
            }
        }
        if constexpr (!Spec::has_image_buffers) {
            if (!info.image_buffer_descriptors.empty()) {
                return false;
            }
        }
        if constexpr (!Spec::has_images) {
            if (!info.image_descriptors.empty()) {
                return false;
            }
        }
    }
    return true;
}

using ConfigureFuncPtr = bool (*)(GraphicsPipeline*, bool, bool);

template <typename Spec, typename... Specs>
ConfigureFuncPtr FindSpec(const std::array<VkShaderModule, NUM_STAGES>& modules,
                          const std::array<Shader::Info, NUM_STAGES>& stage_infos) {
    if constexpr (sizeof...(Specs) > 0) {
        if (!Passes<Spec>(modules, stage_infos)) {
            return FindSpec<Specs...>(modules, stage_infos);
        }
    }
    return GraphicsPipeline::MakeConfigureSpecFunc<Spec>();
}

struct SimpleVertexFragmentSpec {
    static constexpr std::array<bool, 5> enabled_stages{true, false, false, false, true};
    static constexpr bool has_storage_buffers = false;
    static constexpr bool has_texture_buffers = false;
    static constexpr bool has_image_buffers = false;
    static constexpr bool has_images = false;
};

struct SimpleVertexSpec {
    static constexpr std::array<bool, 5> enabled_stages{true, false, false, false, false};
    static constexpr bool has_storage_buffers = false;
    static constexpr bool has_texture_buffers = false;
    static constexpr bool has_image_buffers = false;
    static constexpr bool has_images = false;
};

struct SimpleStorageSpec {
    static constexpr std::array<bool, 5> enabled_stages{true, false, false, false, true};
    static constexpr bool has_storage_buffers = true;
    static constexpr bool has_texture_buffers = false;
    static constexpr bool has_image_buffers = false;
    static constexpr bool has_images = false;
};

struct SimpleImageSpec {
    static constexpr std::array<bool, 5> enabled_stages{true, false, false, false, true};
    static constexpr bool has_storage_buffers = false;
    static constexpr bool has_texture_buffers = false;
    static constexpr bool has_image_buffers = false;
    static constexpr bool has_images = true;
};

struct DefaultSpec {
    static constexpr std::array<bool, 5> enabled_stages{true, true, true, true, true};
    static constexpr bool has_storage_buffers = true;
    static constexpr bool has_texture_buffers = true;
    static constexpr bool has_image_buffers = true;
    static constexpr bool has_images = true;
};

enum class LibraryBuild { Whole, Linked, Parts };

void ReportLibraryBuild(LibraryBuild kind, std::chrono::steady_clock::duration time,
                        bool parts_skipped = false) {
    static std::mutex mutex;
    static std::array<u32, 3> count{};
    static std::array<std::chrono::steady_clock::duration, 3> total{};
    static u32 skipped{};
    static auto window = std::chrono::steady_clock::now();
    std::scoped_lock lock{mutex};
    const size_t index = static_cast<size_t>(kind);
    ++count[index];
    total[index] += time;
    skipped += parts_skipped ? 1 : 0;
    const auto now = std::chrono::steady_clock::now();
    if (now - window < std::chrono::seconds{10}) {
        return;
    }
    const auto mean = [&](LibraryBuild which) {
        const size_t i = static_cast<size_t>(which);
        return count[i] ? std::chrono::duration<double, std::milli>(total[i]).count() / count[i]
                        : 0.0;
    };
    LOG_INFO(Render_Vulkan,
             "Graphics pipeline library in the last 10 s: {} linked from compiled parts ({:.1f} "
             "ms mean), {} compiled whole ({:.1f} ms mean, {} with shaders no other pipeline "
             "shares, so no parts), {} part sets compiled in the background ({:.1f} ms mean)",
             count[1], mean(LibraryBuild::Linked), count[0], mean(LibraryBuild::Whole), skipped,
             count[2], mean(LibraryBuild::Parts));
    count = {};
    total = {};
    skipped = 0;
    window = now;
}

ConfigureFuncPtr ConfigureFunc(const std::array<VkShaderModule, NUM_STAGES>& modules,
                               const std::array<Shader::Info, NUM_STAGES>& infos) {
    return FindSpec<SimpleVertexSpec, SimpleVertexFragmentSpec, SimpleStorageSpec, SimpleImageSpec,
                    DefaultSpec>(modules, infos);
}
}

GraphicsPipeline::GraphicsPipeline(
    Scheduler& scheduler_, BufferCache& buffer_cache_, TextureCache& texture_cache_,
    vk::PipelineCache& pipeline_cache_, VideoCore::ShaderNotify* shader_notify,
    const Device& device_, DescriptorPool& descriptor_pool,
    GuestDescriptorQueue& guest_descriptor_queue_, DescriptorBufferRing& descriptor_buffer_ring_,
    Common::ThreadWorker* worker_thread,
    PipelineStatistics* pipeline_statistics, RenderPassCache& render_pass_cache,
    const GraphicsPipelineCacheKey& key_, std::array<vk::ShaderModule, NUM_STAGES> stages,
    const std::array<const Shader::Info*, NUM_STAGES>& infos,
    std::function<std::array<vk::ShaderModule, NUM_STAGES>()> emit_stages,
    std::optional<MeshEmulationSetup> mesh_emulation_,
    std::shared_ptr<const GraphicsShaderSet> shader_set_,
    GraphicsPipelineLibraryCache* library_cache_, Common::ThreadWorker* library_part_workers_,
    PipelineLayoutCache* layout_cache, bool fill_library_parts_,
    EmulatedBindlessTable* bindless_table_)
    : key{key_}, device{device_}, texture_cache{texture_cache_}, buffer_cache{buffer_cache_},
      pipeline_cache(pipeline_cache_), scheduler{scheduler_},
      guest_descriptor_queue{guest_descriptor_queue_},
      descriptor_buffer_ring{descriptor_buffer_ring_}, spv_modules{std::move(stages)},
      shader_set{std::move(shader_set_)}, library_cache{library_cache_},
      library_part_workers{library_part_workers_}, build_workers{worker_thread},
      fill_library_parts{fill_library_parts_},
      mesh_emulation{std::move(mesh_emulation_)} {
    for (size_t i = 0; i < key.state.color_formats.size(); ++i) {
        if (key.state.color_formats[i] != static_cast<u8>(Tegra::RenderTargetFormat::NONE)) {
            color_slots |= 1U << i;
        }
    }
    for (size_t stage = 0; stage < NUM_STAGES; ++stage) {
        modules[stage] = shader_set ? *shader_set->modules[stage] : *spv_modules[stage];
    }
    for (size_t stage = 0; stage < NUM_STAGES; ++stage) {
        const Shader::Info* const info{infos[stage]};
        if (!info) {
            continue;
        }
        stage_infos[stage] = *info;
        for (auto& desc : stage_infos[stage].texture_descriptors) {
            if (desc.bindless) {
                bindless_table = bindless_table_;
                desc.count = 0;
            }
        }
        if (VideoCommon::TextureHandleCache::Enabled()) {
            handle_caches[stage].resize(info->handle_programs.size());
            delta_handle_program_values[stage].resize(info->handle_programs.size());
        }
        enabled_uniform_buffer_masks[stage] = info->constant_buffer_mask;
        std::ranges::copy(info->constant_buffer_used_sizes, uniform_buffer_sizes[stage].begin());
        num_image_elements += Shader::NumDescriptors(info->texture_buffer_descriptors);
        num_image_elements += Shader::NumDescriptors(info->image_buffer_descriptors);
        num_textures += Shader::NumDescriptors(stage_infos[stage].texture_descriptors);
        num_image_elements += Shader::NumDescriptors(stage_infos[stage].texture_descriptors);
        num_image_elements += Shader::NumDescriptors(info->image_descriptors);
        num_descriptor_entries += NumDescriptorEntries(stage_infos[stage]);
        has_render_area_push_constants |= info->uses_render_area;
    }
    direct_sampled_bindings = num_textures != 0 && num_textures <= 32 &&
                              num_image_elements == num_textures &&
                              std::ranges::all_of(stage_infos, [](const Shader::Info& info) {
                                  return std::ranges::all_of(info.texture_descriptors,
                                                             [](const auto& desc) {
                                      return desc.handle_program == ~0U && !desc.has_secondary;
                                  });
                              });
    fragment_has_color0_output = stage_infos[NUM_STAGES - 1].stores_frag_color[0];
    selects_viewport = std::ranges::any_of(stage_infos, [](const Shader::Info& info) {
        return info.stores[Shader::IR::Attribute::ViewportIndex] ||
               info.stores[Shader::IR::Attribute::ViewportMask];
    });
    for (size_t rt = 0; rt < Maxwell::NumRenderTargets; ++rt) {
        color_output_mask |= u32{stage_infos[NUM_STAGES - 1].frag_color_components[rt]}
                             << (rt * 4);
    }
    const auto any_written = [](const auto& descriptors) {
        return std::ranges::any_of(descriptors, [](const auto& desc) { return desc.is_written; });
    };
    writes_storage = std::ranges::any_of(stage_infos, [&](const Shader::Info& info) {
        return info.stores_global_memory || any_written(info.storage_buffers_descriptors) ||
               any_written(info.image_descriptors) || any_written(info.image_buffer_descriptors);
    });
    writes_images = std::ranges::any_of(stage_infos, [&](const Shader::Info& info) {
        return any_written(info.image_descriptors) || any_written(info.image_buffer_descriptors);
    });
    const auto block = [&](DeltaBlocker blocker) {
        if (delta_blocker == DeltaBlocker::None) {
            delta_blocker = blocker;
        }
    };
    if (writes_images) {
        block(DeltaBlocker::WritesImages);
    }
    if (mesh_emulation) {
        block(DeltaBlocker::Mesh);
    }
    std::array<std::vector<u8>, NUM_STAGES> handle_program_uses;
    for (size_t stage = 0; stage < NUM_STAGES; ++stage) {
        handle_program_uses[stage].assign(stage_infos[stage].handle_programs.size(), 0);
    }
    for (size_t stage = 0; stage < NUM_STAGES; ++stage) {
        const Shader::Info& info = stage_infos[stage];
        u32& handles = handle_constant_buffers[stage];
        const auto add_handle_program = [&](u32 program) {
            if (program >= info.handle_programs.size() ||
                program >= handle_program_uses[stage].size() ||
                !VideoCommon::TextureHandleCache::Enabled() ||
                handle_program_uses[stage][program] != 0) {
                block(DeltaBlocker::ComputedHandles);
                return;
            }
            handle_program_uses[stage][program] = 1;
            delta_handle_programs[stage].push_back(program);
        };
        const auto add_descriptor_handle_program = [&](const auto& desc) {
            if (desc.handle_program == ~0U) {
                return;
            }
            if (desc.count != 1) {
                block(DeltaBlocker::ComputedHandles);
                return;
            }
            add_handle_program(desc.handle_program);
        };
        for (const auto& desc : info.texture_buffer_descriptors) {
            if (desc.handle_program != ~0U) {
                add_descriptor_handle_program(desc);
                continue;
            }
            handles |= 1U << desc.cbuf_index;
            if (desc.has_secondary) {
                handles |= 1U << desc.secondary_cbuf_index;
            }
        }
        for (const auto& desc : info.image_buffer_descriptors) {
            if (desc.handle_program != ~0U) {
                add_descriptor_handle_program(desc);
                continue;
            }
            handles |= 1U << desc.cbuf_index;
        }
        for (const auto& desc : info.texture_descriptors) {
            if (desc.handle_program != ~0U) {
                add_descriptor_handle_program(desc);
                continue;
            }
            handles |= 1U << desc.cbuf_index;
            if (desc.has_secondary) {
                handles |= 1U << desc.secondary_cbuf_index;
            }
        }
        for (const auto& desc : info.image_descriptors) {
            if (desc.handle_program != ~0U) {
                add_descriptor_handle_program(desc);
                continue;
            }
            handles |= 1U << desc.cbuf_index;
        }
    }


    DescriptorLayoutBuilder builder{MakeBuilder(device, stage_infos, mesh_emulation)};
    if (builder.UsesBindlessTable()) {
        ASSERT_MSG(bindless_table, "Program samples through the bindless table, which is off");
        builder.UseBindlessTable(bindless_table->Layout());
    }
    uses_push_descriptor = !mesh_emulation && builder.CanUsePushDescriptor();
    uses_descriptor_buffer = !mesh_emulation && !bindless_table &&
                             builder.CanUseDescriptorBuffer() && descriptor_buffer_ring.IsValid();
    const u32 emulation_buffers{mesh_emulation ? (mesh_emulation->has_task ? 4U : 1U) : 0U};
    num_descriptor_entries += emulation_buffers;
    const auto make_layouts = [&](bool use_descriptor_buffer) {
        return layout_cache && !mesh_emulation
                   ? layout_cache->Get(builder, uses_push_descriptor, use_descriptor_buffer)
                   : std::shared_ptr<const PipelineLayouts>{
                         builder.CreateLayouts(uses_push_descriptor, use_descriptor_buffer)};
    };
    layouts = make_layouts(uses_descriptor_buffer);
    if (uses_descriptor_buffer) {
        descriptor_buffer_layout = layouts->buffer_layout;
        if (!descriptor_buffer_ring.CanAllocate(descriptor_buffer_layout.size)) {
            LOG_WARNING(Render_Vulkan,
                        "Graphics pipeline {:016X} needs {} descriptor bytes per draw, falling back "
                        "to sets",
                        key.Hash(), descriptor_buffer_layout.size);
            uses_descriptor_buffer = false;
            descriptor_buffer_layout = {};
            layouts = make_layouts(false);
        } else {
            last_descriptor_payload.reserve(num_descriptor_entries);
        }
    }
    descriptor_set_layout = *layouts->set_layout;
    pipeline_layout = *layouts->pipeline_layout;
    descriptor_update_template = *layouts->update_template;

    const VkDescriptorSetLayout set_layout{descriptor_set_layout};
    if (!uses_descriptor_buffer) {
        if (!uses_push_descriptor && mesh_emulation) {
            std::array<Shader::Info, NUM_STAGES + 1> bank_infos{};
            std::ranges::copy(stage_infos, bank_infos.begin());
            bank_infos.back().storage_buffers_descriptors.push_back({
                .cbuf_index = 0,
                .cbuf_offset = 0,
                .count = emulation_buffers,
                .is_written = true,
            });
            descriptor_allocator =
                descriptor_pool.Allocator(device, scheduler, set_layout, bank_infos);
            if (mesh_emulation->has_task) {
                std::array<VkDescriptorSetLayoutBinding, 4> bindings{};
                for (u32 binding = 0; binding < bindings.size(); ++binding) {
                    bindings[binding] = {
                        .binding = binding,
                        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                        .descriptorCount = 1,
                        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
                        .pImmutableSamplers = nullptr,
                    };
                }
                distribution_set_layout = device.GetLogical().CreateDescriptorSetLayout({
                    .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                    .pNext = nullptr,
                    .flags = 0,
                    .bindingCount = static_cast<u32>(bindings.size()),
                    .pBindings = bindings.data(),
                });
                const VkDescriptorSetLayout distribution_set{*distribution_set_layout};
                const VkPushConstantRange range{
                    .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
                    .offset = 0,
                    .size = sizeof(Shader::Backend::SPIRV::MeshEmulationDistributionConstants),
                };
                distribution_layout = device.GetLogical().CreatePipelineLayout({
                    .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                    .pNext = nullptr,
                    .flags = 0,
                    .setLayoutCount = 1,
                    .pSetLayouts = &distribution_set,
                    .pushConstantRangeCount = 1,
                    .pPushConstantRanges = &range,
                });
                distribution_allocator = descriptor_pool.Allocator(
                    device, scheduler, distribution_set, DescriptorBankInfo{
                                                             .storage_buffers = 4,
                                                             .score = 4,
                                                         });
            }
        } else if (!uses_push_descriptor) {
            descriptor_allocator =
                descriptor_pool.Allocator(device, scheduler, set_layout, stage_infos);
        }
    }

    const auto queued_at = std::chrono::steady_clock::now();
    auto func{[this, shader_notify, &render_pass_cache, pipeline_statistics, queued_at] {
        const auto started_at = std::chrono::steady_clock::now();
        const auto complete = [&] {
            if (shader_notify) {
                shader_notify->MarkShaderComplete();
            }
            std::scoped_lock lock{build_mutex};
            is_built = true;
            build_condvar.notify_all();
        };
        {
            SCOPE_EXIT { complete(); };
            VkRenderPass render_pass{};
            if (const VkResult result =
                    render_pass_cache.TryGet(MakeRenderPassKey(key.state, device), render_pass);
                result != VK_SUCCESS) {
                LOG_ERROR(Render_Vulkan, "Graphics pipeline {:016x} render pass creation failed: {}",
                          key.Hash(), string_VkResult(result));
                return;
            }
            try {
                Validate();
                MakePipeline(render_pass);
            } catch (const vk::Exception& exception) {
                pipeline.reset();
                LOG_ERROR(Render_Vulkan,
                          "Graphics pipeline {:016x} build failed: {} (stages: tcs={} tes={} "
                          "geom={}, patch control points {}, device max patch size {})",
                          key.Hash(), exception.what(), modules[1] ? 1 : 0, modules[2] ? 1 : 0,
                          modules[3] ? 1 : 0, key.state.patch_control_points_minus_one.Value() + 1,
                          device.GetMaxTessellationPatchSize());
                return;
            }
            if (!pipeline) {
                LOG_WARNING(Render_Vulkan, "Graphics pipeline {:016x} has no host pipeline",
                            key.Hash());
                return;
            }
            if (pipeline_statistics) {
                try {
                    pipeline_statistics->Collect(device, *pipeline);
                } catch (const vk::Exception& exception) {
                    LOG_DEBUG(Render_Vulkan, "Graphics pipeline statistics failed: {}",
                              exception.what());
                }
            }
            for (vk::ShaderModule& module : spv_modules) {
                module.reset();
            }
            modules = {};
            ReportPipelineBuild("Graphics", key.Hash(), queued_at, started_at);
        }
        if (compiled_whole_for_library) {
            QueueLibraryParts(render_pass_cache);
        }
    }};
    configure_func = ConfigureFunc(modules, stage_infos);
    build_task = std::move(func);
    if (shader_notify) {
        shader_notify->MarkShaderBuilding();
    }
    if (worker_thread) {
        worker_thread->QueueWork([this] { RunBuild(); });
    } else {
        RunBuild();
    }
}

bool GraphicsPipeline::Nx2MayWriteMemory() const noexcept {
    for (const Shader::Info& info : stage_infos) {
        if (info.stores_global_memory || info.uses_global_increment ||
            info.uses_global_decrement || info.uses_int64_bit_atomics ||
            info.uses_atomic_f32_add || info.uses_atomic_f16x2_add ||
            info.uses_atomic_f16x2_min || info.uses_atomic_f16x2_max ||
            info.uses_atomic_f32x2_add || info.uses_atomic_f32x2_min ||
            info.uses_atomic_f32x2_max || info.uses_atomic_s32_min || info.uses_atomic_s32_max ||
            info.uses_atomic_image_u32 || info.uses_typeless_image_writes ||
            info.is_task || info.is_mesh) {
            return true;
        }
        for (const auto& desc : info.storage_buffers_descriptors) {
            if (desc.is_written) {
                return true;
            }
        }
        for (const auto& desc : info.image_buffer_descriptors) {
            if (desc.is_written) {
                return true;
            }
        }
        for (const auto& desc : info.image_descriptors) {
            if (desc.is_written) {
                return true;
            }
        }
    }
    return false;
}

void GraphicsPipeline::RunBuild() {
    if (build_claimed.exchange(true)) {
        return;
    }
    build_task();
    build_task = nullptr;
}

namespace {
bool ReuseTransitionKeys() {
    static constexpr bool enabled = true;
    return enabled;
}
}

GraphicsPipeline* GraphicsPipeline::Next(const GraphicsPipelineCacheKey& current_key) noexcept {
    static constexpr bool hash_transitions = true;
    if (hash_transitions && ReuseTransitionKeys()) {
        const size_t hash = current_key.Hash();
        if (transition_hash == hash && key == current_key) {
            return this;
        }
        static constexpr bool packed_hashes = true;
        if (packed_hashes) {
            for (size_t i = 0; i < transitions.size(); ++i) {
                if (transition_hashes[i] == hash && transitions[i]->Key() == current_key) {
                    return transitions[i];
                }
            }
        } else {
            for (GraphicsPipeline* const candidate : transitions) {
                if (candidate->transition_hash == hash && candidate->Key() == current_key) {
                    return candidate;
                }
            }
        }
        return nullptr;
    }
    if (key == current_key) {
        return this;
    }
    if (ReuseTransitionKeys()) {
        for (GraphicsPipeline* const candidate : transitions) {
            if (candidate->Key() == current_key) {
                return candidate;
            }
        }
        return nullptr;
    }
    const auto it{std::find(transition_keys.begin(), transition_keys.end(), current_key)};
    return it != transition_keys.end() ? transitions[std::distance(transition_keys.begin(), it)]
                                       : nullptr;
}

void GraphicsPipeline::AddTransition(GraphicsPipeline* transition) {
    if (ReuseTransitionKeys()) {
        if (transitions.size() < 16 &&
            std::find(transitions.begin(), transitions.end(), transition) == transitions.end()) {
            transition_hashes[transitions.size()] = transition->transition_hash;
            transitions.push_back(transition);
        }
        return;
    }
    if (transition_keys.size() >= 16) {
        return;
    }
    transition_keys.push_back(transition->key);
    transitions.push_back(transition);
}

template <typename Spec>
bool GraphicsPipeline::ConfigureImpl(bool is_indexed, bool use_generated_indices) {
    boost::container::small_vector<VideoCommon::ImageViewInOut, 160> views;
    boost::container::small_vector<VideoCommon::SamplerId, 96> samplers;
    views.reserve(num_image_elements);
    samplers.reserve(num_textures);

    namespace Profile = VideoCommon::Nx2Profile;
    if (num_image_elements != 0 || num_textures != 0 || bindless_table) {
        Profile::Scope scope{Profile::Zone::SyncDescriptors};
        texture_cache.SynchronizeDescriptors(false);
    }
    if (bindless_table) {
        bindless_table->Sync(texture_cache);
    }

    buffer_cache.SetUniformBuffersState(enabled_uniform_buffer_masks, &uniform_buffer_sizes);

    const auto& regs{maxwell3d->regs};
    const bool uses_depth_feedback = depth_feedback != VideoCommon::DepthFeedback::None;
    if (uses_depth_feedback) {
        texture_cache.UpdateRenderTargets(false);
    }
    const auto& scissor = regs.scissor_test[0];
    if (regs.rt_control.count != 0 &&
        regs.rt[regs.rt_control.Map(0)].width >= VideoCommon::MinFeedbackRegionWidth &&
        regs.viewport_scale_offset_enabled &&
        regs.window_origin.mode == Maxwell::WindowOrigin::Mode::UpperLeft &&
        scissor.enable && scissor.max_x > scissor.min_x && scissor.max_y > scissor.min_y &&
        !Settings::values.resolution_info.active &&
        !regs.transform_feedback_enabled && !Nx2MayWriteMemory() &&
        std::ranges::none_of(stage_infos, [](const Shader::Info& info) {
            return info.stores[Shader::IR::Attribute::ViewportIndex];
        })) {
        texture_cache.SetFeedbackDrawRegion(VideoCommon::Region2D{
            {static_cast<s32>(scissor.min_x.Value()), static_cast<s32>(scissor.min_y.Value())},
            {static_cast<s32>(scissor.max_x.Value()), static_cast<s32>(scissor.max_y.Value())}});
    }
    SCOPE_EXIT {
        texture_cache.SetFeedbackDrawRegion(std::nullopt);
    };
    const bool via_header_index{regs.sampler_binding == Maxwell::SamplerBinding::ViaHeaderBinding};
    enum class ReuseMode { Off, On, Verify };
    static const ReuseMode reuse_mode = [] {
        const char* value = std::getenv("EDEN_NX2_SAMPLED_BINDINGS");
        if (value && std::string_view{value} == "verify") {
            return ReuseMode::Verify;
        }
        return value && value[0] == '0' ? ReuseMode::Off : ReuseMode::On;
    }();
    const bool verify_sampled = reuse_mode == ReuseMode::Verify;
    const bool use_sampled_memo = reuse_mode != ReuseMode::Off &&
                                  direct_sampled_bindings && gpu_memory->UsesNativeTiling();
    boost::container::small_vector<VideoCommon::SampledBindingInput, 32> sampled_inputs;
    boost::container::small_vector<DeltaHandleWord, 32> built_handle_words;
    bool built_handle_words_ready = true;
    const u64 built_handle_shim = gpu_memory->GetNativeSyncpointShim();
    const auto record_handle_word = [&](GPUVAddr word_addr, u32 value) {
        if (!built_handle_words_ready) {
            return;
        }
        if (built_handle_shim != 0 && word_addr >= built_handle_shim &&
            word_addr - built_handle_shim <
                Tegra::MemoryManager::NumShimSyncpoints * sizeof(u32)) {
            built_handle_words_ready = false;
            return;
        }
        const GPUVAddr offset = word_addr & Core::Memory::YUZU_PAGEMASK;
        const u8* ptr = offset + sizeof(u32) <= Core::Memory::YUZU_PAGESIZE
                            ? gpu_memory->GetPointer(word_addr)
                            : nullptr;
        if (ptr == nullptr) {
            built_handle_words_ready = false;
            return;
        }
        built_handle_words.push_back({ptr, value});
    };
    bool reuse_sampled = false;
    if (use_sampled_memo && sampled_bindings.entries.size() == num_textures) {
        views.resize(num_textures);
        samplers.resize(num_textures);
        reuse_sampled = texture_cache.ReuseSampledBindings(
            sampled_bindings, via_header_index, {views.data(), views.size()},
            {samplers.data(), samplers.size()}, verify_sampled);
        if (!reuse_sampled || verify_sampled) {
            views.clear();
            samplers.clear();
        }
    }
    const bool resolve_sampled = !reuse_sampled || verify_sampled;
    if (!resolve_sampled) {
        for (const auto& entry : sampled_bindings.entries) {
            if (entry.handle == nullptr) {
                built_handle_words_ready = false;
                break;
            }
            built_handle_words.push_back({entry.handle, entry.input.value});
        }
    }
    if (use_sampled_memo) {
        sampled_binding_misses = reuse_sampled ? 0 : sampled_binding_misses + 1;
        Profile::Add(reuse_sampled ? Profile::Counter::SampledMemoHits
                                   : Profile::Counter::SampledMemoMisses,
                     1);
        if (!reuse_sampled && sampled_bindings.entries.size() != num_textures) {
            Profile::Add(Profile::Counter::SampledFailNotRemembered, 1);
        }
    }
    const bool remember_sampled = use_sampled_memo &&
                                  (verify_sampled || sampled_binding_misses <= 8 ||
                                   (sampled_binding_misses & 15) == 0);
    u32 last_sampler_handle = ~0U;
    VideoCommon::SamplerId last_sampler{};
    const auto config_stage{[&](size_t stage) LAMBDA_FORCEINLINE {
        const Shader::Info& info{stage_infos[stage]};
        buffer_cache.UnbindGraphicsStorageBuffers(stage);
        if constexpr (Spec::has_storage_buffers) {
            size_t ssbo_index{};
            for (const auto& desc : info.storage_buffers_descriptors) {
                ASSERT(desc.count == 1);
                buffer_cache.BindGraphicsStorageBuffer(stage, ssbo_index, desc.cbuf_index,
                                                       desc.cbuf_offset, desc.is_written,
                                                       desc.indirect_offset);
                ++ssbo_index;
            }
        }
        if (!resolve_sampled) {
            return true;
        }
        const auto& cbufs{maxwell3d->state.shader_stages[stage].const_buffers};
        Tegra::MemoryManager::ReadPageCache handle_page{};
        const bool cache_handles{
            VideoCommon::Nx2Perf::On(VideoCommon::Nx2Perf::Opt::HandlePageCache)};
        const auto read_word{[&](GPUVAddr word_addr) -> u32 {
            if (!cache_handles) {
                const u32 value = gpu_memory->Read<u32>(word_addr);
                record_handle_word(word_addr, value);
                return value;
            }
            const u32 value{gpu_memory->ReadU32(word_addr, handle_page)};
            if (VideoCommon::Nx2Perf::Verify()) [[unlikely]] {
                const u32 expected{gpu_memory->Read<u32>(word_addr)};
                if (value != expected) {
                    LOG_ERROR(Render_Vulkan, "Nx2Perf handle_page_cache: {:#x} read {:#x}, not {:#x}",
                              word_addr, value, expected);
                    record_handle_word(word_addr, expected);
                    return expected;
                }
            }
            record_handle_word(word_addr, value);
            return value;
        }};
        const auto read_handle{[&](const auto& desc, u32 index) {
            if (desc.handle_program != ~0U) {
                const auto cbuf_address = [&](u32 cbuf) -> GPUVAddr {
                    return cbuf < cbufs.size() && cbufs[cbuf].enabled ? cbufs[cbuf].address
                                                                  : GPUVAddr{};
                };
                const bool cacheable{VideoCommon::TextureHandleCache::Enabled() &&
                                     desc.count == 1};
                const u32 raw = cacheable
                                    ? handle_caches[stage][desc.handle_program].Evaluate(
                                          info, desc.handle_program, *gpu_memory, cbuf_address,
                                          device.GetStorageBufferAlignment(), index)
                                    : VideoCommon::EvaluateTextureHandle(
                                          info, desc.handle_program, *gpu_memory, cbuf_address,
                                          device.GetStorageBufferAlignment(), index);
                if (cacheable && desc.handle_program < delta_handle_program_values[stage].size()) {
                    delta_handle_program_values[stage][desc.handle_program] = raw;
                }
                return TexturePair(raw, via_header_index);
            }
            ASSERT(cbufs[desc.cbuf_index].enabled);
            const u32 index_offset{Shader::DescriptorElementOffset(desc, index)};
            const u32 offset{desc.cbuf_offset + index_offset};
            const GPUVAddr addr{cbufs[desc.cbuf_index].address + offset};
            if constexpr (std::is_same_v<decltype(desc), const Shader::TextureDescriptor&> ||
                          std::is_same_v<decltype(desc), const Shader::TextureBufferDescriptor&>) {
                if (desc.has_secondary) {
                    ASSERT(cbufs[desc.secondary_cbuf_index].enabled);
                    const u32 second_offset{desc.secondary_cbuf_offset};
                    const GPUVAddr separate_addr{cbufs[desc.secondary_cbuf_index].address +
                                                 second_offset};
                    const u32 lhs_raw{read_word(addr) << desc.shift_left};
                    const u32 rhs_raw{read_word(separate_addr)
                                      << desc.secondary_shift_left};
                    const u32 raw{lhs_raw | rhs_raw};
                    return TexturePair(raw, via_header_index);
                }
            }
            const u32 word = read_word(addr);
            if (remember_sampled) {
                sampled_inputs.push_back({addr, cbufs[desc.cbuf_index].address, word,
                                          static_cast<u8>(stage),
                                          static_cast<u8>(desc.cbuf_index)});
            }
            return TexturePair(word, via_header_index);
        }};
        const auto add_image{[&](const auto& desc, bool blacklist) LAMBDA_FORCEINLINE {
            for (u32 index = 0; index < desc.count; ++index) {
                const auto handle{read_handle(desc, index)};
                views.push_back({
                    .index = handle.first,
                    .blacklist = blacklist,
                    .id = {}
                });
            }
        }};
        if constexpr (Spec::has_texture_buffers) {
            for (const auto& desc : info.texture_buffer_descriptors) {
                add_image(desc, false);
            }
        }
        if constexpr (Spec::has_image_buffers) {
            for (const auto& desc : info.image_buffer_descriptors) {
                add_image(desc, false);
            }
        }
        for (const auto& desc : info.texture_descriptors) {
            if (desc.count > 1 && desc.handle_program != ~0U) {
                const auto cbuf_address = [&](u32 cbuf) -> GPUVAddr {
                    return cbuf < cbufs.size() && cbufs[cbuf].enabled ? cbufs[cbuf].address
                                                                  : GPUVAddr{};
                };
                VideoCommon::EvaluateTextureHandles(
                    info, desc.handle_program, *gpu_memory, cbuf_address,
                    device.GetStorageBufferAlignment(), desc.count, [&](u32, u32 raw) {
                        const auto handle{TexturePair(raw, via_header_index)};
                        views.push_back({handle.first});
                        if (handle.second != last_sampler_handle) {
                            last_sampler_handle = handle.second;
                            last_sampler = texture_cache.GetSamplerId(handle.second, false);
                        }
                        samplers.push_back(last_sampler);
                    });
                continue;
            }
            for (u32 index = 0; index < desc.count; ++index) {
                const auto handle{read_handle(desc, index)};
                views.push_back({handle.first});

                if (handle.second != last_sampler_handle) {
                    last_sampler_handle = handle.second;
                    last_sampler = texture_cache.GetSamplerId(handle.second, false);
                }
                samplers.push_back(last_sampler);
            }
        }
        if constexpr (Spec::has_images) {
            for (const auto& desc : info.image_descriptors) {
                add_image(desc, desc.is_written);
            }
        }

        return true;
    }};
    {
        Profile::Scope scope{Profile::Zone::ReadHandles};
        if constexpr (Spec::enabled_stages[0]) {
            config_stage(0);
        }
        if constexpr (Spec::enabled_stages[1]) {
            config_stage(1);
        }
        if constexpr (Spec::enabled_stages[2]) {
            config_stage(2);
        }
        if constexpr (Spec::enabled_stages[3]) {
            config_stage(3);
        }
        if constexpr (Spec::enabled_stages[4]) {
            config_stage(4);
        }
    }
    ASSERT(views.size() == num_image_elements);
    ASSERT(samplers.size() == num_textures);
    if (!resolve_sampled) {
        texture_cache.FinishReusedSampledBindings({views.data(), views.size()});
    } else if (!views.empty()) {
        Profile::Scope scope{Profile::Zone::FillImageViews};
        const std::span view_span{views.data(), views.size()};
        const std::span sampler_span{samplers.data(), samplers.size()};
        texture_cache.FillImageViews(view_span, false, Spec::has_images, !use_sampled_memo);
        if (use_sampled_memo) {
            static thread_local u64 verified_hits{};
            static thread_local u64 eligible{};
            if (reuse_sampled && verify_sampled &&
                texture_cache.ReuseSampledBindings(sampled_bindings, via_header_index,
                                                   view_span, sampler_span, true)) {
                ++verified_hits;
                for (size_t i = 0; i < views.size(); ++i) {
                    const auto& entry = sampled_bindings.entries[i];
                    if (samplers[i] != entry.sampler_id || views[i].id != entry.view.id ||
                        views[i].index != entry.view.index) {
                        LOG_ERROR(Render_Vulkan, "Sampled binding reuse mismatch at slot {}", i);
                    }
                }
            }
            if (verify_sampled && (++eligible & 0x3fff) == 0) {
                LOG_INFO(Render_Vulkan, "Sampled binding reuse: {} verified hits in {} eligible draws",
                         verified_hits, eligible);
            }
            if (remember_sampled) {
                texture_cache.RememberSampledBindings(
                    sampled_bindings, via_header_index,
                    {sampled_inputs.data(), sampled_inputs.size()}, view_span, sampler_span);
            }
            texture_cache.ReplaceAttachmentFeedbackViews(view_span);
        }
    }
    if (uses_depth_feedback) {
        texture_cache.ReplaceAttachmentFeedbackViews({views.data(), views.size()}, depth_feedback);
    } else {
        texture_cache.EndDepthFeedback();
    }
    if (RecordingSampledTextures() || VideoCommon::ResourceTrace::Sampling()) {
        sampled_images.clear();
        size_t view_index{};
        size_t sampler_index{};
        for (size_t stage = 0; stage < Spec::enabled_stages.size(); ++stage) {
            if (!Spec::enabled_stages[stage]) {
                continue;
            }
            const Shader::Info& info{stage_infos[stage]};
            if constexpr (Spec::has_texture_buffers) {
                view_index += Shader::NumDescriptors(info.texture_buffer_descriptors);
            }
            if constexpr (Spec::has_image_buffers) {
                view_index += Shader::NumDescriptors(info.image_buffer_descriptors);
            }
            const u32 textures = Shader::NumDescriptors(info.texture_descriptors);
            for (u32 texture = 0; texture < textures; ++texture, ++view_index, ++sampler_index) {
                sampled_images.push_back({static_cast<u32>(stage), views[view_index].index,
                                          views[view_index].id, samplers[sampler_index]});
            }
            if constexpr (Spec::has_images) {
                view_index += Shader::NumDescriptors(info.image_descriptors);
            }
        }
    }
    if (std::exchange(capture_delta, false) && delta_blocker == DeltaBlocker::None) {
        const auto same_view = [](const VideoCommon::ImageViewInOut& lhs,
                                  const VideoCommon::ImageViewInOut& rhs) {
            return lhs.index == rhs.index && lhs.id == rhs.id;
        };
        if (std::exchange(verify_delta, false)) {
            delta_mismatch = !delta_views_valid ||
                             !std::ranges::equal(views, delta_views, same_view) ||
                             !std::ranges::equal(samplers, delta_samplers);
        }
        if (texture_cache.FeedbackReplaced()) {
            delta_views_valid = false;
            delta_views.clear();
            delta_samplers.clear();
        } else {
            delta_views.assign(views.begin(), views.end());
            delta_samplers.assign(samplers.begin(), samplers.end());
            configured_stages = Spec::enabled_stages;
            delta_views_valid = true;
        }
    }

    if constexpr (Spec::has_texture_buffers || Spec::has_image_buffers) {
        VideoCommon::ImageViewInOut* texture_buffer_it{views.data()};
        const auto bind_stage_info{[&](size_t stage) LAMBDA_FORCEINLINE {
            size_t index{};
            const auto add_buffer{[&](const auto& desc) {
                constexpr bool is_image = std::is_same_v<decltype(desc), const ImageBufferDescriptor&>;
                for (u32 i = 0; i < desc.count; ++i) {
                    bool is_written{false};
                    if constexpr (is_image) {
                        is_written = desc.is_written;
                    }
                    ImageView& image_view{texture_cache.GetImageView(texture_buffer_it->id)};
                    PixelFormat format{image_view.format};
                    if constexpr (is_image) {
                        if (const auto explicit_format{PixelFormatFromImageFormat(desc.format)}) {
                            format = *explicit_format;
                        }
                    }
                    buffer_cache.BindGraphicsTextureBuffer(stage, index, image_view.GpuAddr(),
                                                           image_view.BufferSize(), format,
                                                           is_written, is_image);
                    ++index;
                    ++texture_buffer_it;
                }
            }};
            buffer_cache.UnbindGraphicsTextureBuffers(stage);

            const Shader::Info& info{stage_infos[stage]};
            if constexpr (Spec::has_texture_buffers) {
                for (const auto& desc : info.texture_buffer_descriptors) {
                    add_buffer(desc);
                }
            }
            if constexpr (Spec::has_image_buffers) {
                for (const auto& desc : info.image_buffer_descriptors) {
                    add_buffer(desc);
                }
            }
            texture_buffer_it += Shader::NumDescriptors(info.texture_descriptors);
            if constexpr (Spec::has_images) {
                texture_buffer_it += Shader::NumDescriptors(info.image_descriptors);
            }
        }};
        Profile::Scope scope{Profile::Zone::TextureBuffers};
        if constexpr (Spec::enabled_stages[0]) {
            bind_stage_info(0);
        }
        if constexpr (Spec::enabled_stages[1]) {
            bind_stage_info(1);
        }
        if constexpr (Spec::enabled_stages[2]) {
            bind_stage_info(2);
        }
        if constexpr (Spec::enabled_stages[3]) {
            bind_stage_info(3);
        }
        if constexpr (Spec::enabled_stages[4]) {
            bind_stage_info(4);
        }
    } else {
        if constexpr (Spec::enabled_stages[0]) {
            buffer_cache.UnbindGraphicsTextureBuffers(0);
        }
        if constexpr (Spec::enabled_stages[1]) {
            buffer_cache.UnbindGraphicsTextureBuffers(1);
        }
        if constexpr (Spec::enabled_stages[2]) {
            buffer_cache.UnbindGraphicsTextureBuffers(2);
        }
        if constexpr (Spec::enabled_stages[3]) {
            buffer_cache.UnbindGraphicsTextureBuffers(3);
        }
        if constexpr (Spec::enabled_stages[4]) {
            buffer_cache.UnbindGraphicsTextureBuffers(4);
        }
    }

    if (regs.transform_feedback_enabled != 0 ||
        (writes_storage && scheduler.HasDeferredWaitForIdle())) {
        scheduler.RequestOutsideRenderPassOperationContext();
    }

    {
        Profile::Scope scope{Profile::Zone::UpdateBuffers};
        buffer_cache.UpdateGraphicsBuffers(is_indexed);
        buffer_cache.BindHostGeometryBuffers(is_indexed, use_generated_indices);
    }

    {
        Profile::Scope scope{Profile::Zone::DescriptorAcquire};
        guest_descriptor_queue.Acquire(scheduler, num_descriptor_entries, uses_descriptor_buffer);
    }

    RescalingPushConstant rescaling;
    RenderAreaPushConstant render_area;
    const VideoCommon::SamplerId* samplers_it{samplers.data()};
    const VideoCommon::ImageViewInOut* views_it{views.data()};
    const auto prepare_stage{[&](size_t stage) LAMBDA_FORCEINLINE {
        {
            Profile::Scope scope{Profile::Zone::BindStageBuffers};
            buffer_cache.BindHostStageBuffers(stage);
        }
        const auto& info{stage_infos[stage]};
        if (!info.texture_descriptors.empty() || !info.image_descriptors.empty() ||
            !info.texture_buffer_descriptors.empty() || !info.image_buffer_descriptors.empty()) {
            Profile::Scope scope{Profile::Zone::PushDescriptors};
            static constexpr bool specialize = true;
            if (specialize) {
                PushImageDescriptors<Spec::has_texture_buffers, Spec::has_image_buffers,
                                     Spec::has_images>(texture_cache, guest_descriptor_queue, info,
                                                       rescaling, samplers_it, views_it);
            } else {
                PushImageDescriptors(texture_cache, guest_descriptor_queue, info, rescaling,
                                     samplers_it, views_it);
            }
        }
    }};
    if constexpr (Spec::enabled_stages[0]) {
        prepare_stage(0);
    }
    if constexpr (Spec::enabled_stages[1]) {
        prepare_stage(1);
    }
    if constexpr (Spec::enabled_stages[2]) {
        prepare_stage(2);
    }
    if constexpr (Spec::enabled_stages[3]) {
        prepare_stage(3);
    }
    if constexpr (Spec::enabled_stages[4]) {
        prepare_stage(4);
    }
    if (has_render_area_push_constants) [[unlikely]] {
        render_area.uses_render_area = true;
        const u32 clip_width = regs.surface_clip.width, clip_height = regs.surface_clip.height;
        const bool clip_set = clip_width != 0 && clip_height != 0;
        render_area.words = {static_cast<float>(clip_set ? clip_width : u32{regs.rt[0].width}),
                             static_cast<float>(clip_set ? clip_height : u32{regs.rt[0].height})};
    }
    if (mesh_emulation) {
        if (!mesh_output_buffer) {
            return false;
        }
        guest_descriptor_queue.AddBuffer(mesh_output_buffer, mesh_output_offset, mesh_output_size);
        if (mesh_emulation->has_task) {
            for (size_t index = 0; index < 3; ++index) {
                const MeshEmulationBuffer& task_buffer{mesh_task_buffers[index]};
                if (!task_buffer.buffer) {
                    return false;
                }
                guest_descriptor_queue.AddBuffer(task_buffer.buffer, task_buffer.offset,
                                                 task_buffer.size);
            }
        }
    }
    if (buffer_cache.any_buffer_uploaded) {
        buffer_cache.runtime.PostCopyBarrier();
        buffer_cache.any_buffer_uploaded = false;
    }
    delta_handle_words.assign(built_handle_words.begin(), built_handle_words.end());
    delta_handle_words_ready = built_handle_words_ready;
    delta_handle_shim = built_handle_shim;
    {
        Profile::Scope scope{Profile::Zone::RenderTargets};
        if (!uses_depth_feedback) {
            texture_cache.UpdateRenderTargets(false);
        }
        const std::span<const VideoCommon::ImageViewInOut> view_span{views.data(), views.size()};
        if (!view_span.empty()) {
            texture_cache.CheckFeedbackLoop(view_span);
        }
        if (scheduler.HasFragmentBarrier() &&
            (scheduler.RenderPassHasStores() ||
             (!view_span.empty() && texture_cache.SamplesRenderTarget(view_span)))) {
            scheduler.RequestOutsideRenderPassOperationContext();
        }
    }
    if (IsRejected()) {
        return false;
    }
    Profile::Scope scope{Profile::Zone::ConfigureDraw};
    return ConfigureDraw(rescaling, render_area, is_indexed);
}

bool GraphicsPipeline::ValidateDeltaHandles(Tegra::Engines::Maxwell3D& maxwell3d,
                                             Tegra::MemoryManager& memory) {
    if (memory.GetNativeSyncpointShim() != delta_handle_shim) {
        return false;
    }
    if (delta_handle_words_ready) {
        for (const DeltaHandleWord& word : delta_handle_words) {
            if (std::memcmp(word.ptr, &word.value, sizeof(word.value)) != 0) {
                return false;
            }
        }
    }
    for (size_t stage = 0; stage < NUM_STAGES; ++stage) {
        if (delta_handle_programs[stage].empty()) {
            continue;
        }
        const auto& cbufs = maxwell3d.state.shader_stages[stage].const_buffers;
        const auto cbuf_address = [&](u32 cbuf) -> GPUVAddr {
            return cbuf < cbufs.size() && cbufs[cbuf].enabled ? cbufs[cbuf].address
                                                              : GPUVAddr{};
        };
        const Shader::Info& info = stage_infos[stage];
        for (const u32 program : delta_handle_programs[stage]) {
            if (program >= info.handle_programs.size() || program >= handle_caches[stage].size() ||
                program >= delta_handle_program_values[stage].size()) {
                return false;
            }
            const u32 raw = handle_caches[stage][program].Evaluate(
                info, program, memory, cbuf_address, device.GetStorageBufferAlignment(), 0);
            if (raw != delta_handle_program_values[stage][program]) {
                return false;
            }
        }
    }
    return true;
}

bool GraphicsPipeline::ConfigureDelta(bool is_indexed) {
    namespace Profile = VideoCommon::Nx2Profile;
    const auto& regs{maxwell3d->regs};
    delta_draw_views.assign(delta_views.begin(), delta_views.end());
    texture_cache.ReplaceAttachmentFeedbackViews(delta_draw_views);
    buffer_cache.SetUniformBuffersState(enabled_uniform_buffer_masks, &uniform_buffer_sizes);
    {
        Profile::Scope scope{Profile::Zone::ReadHandles};
        for (size_t stage = 0; stage < NUM_STAGES; ++stage) {
            if (!configured_stages[stage]) {
                continue;
            }
            buffer_cache.UnbindGraphicsStorageBuffers(stage);
            size_t ssbo_index{};
            for (const auto& desc : stage_infos[stage].storage_buffers_descriptors) {
                ASSERT(desc.count == 1);
                buffer_cache.BindGraphicsStorageBuffer(stage, ssbo_index, desc.cbuf_index,
                                                       desc.cbuf_offset, desc.is_written,
                                                       desc.indirect_offset);
                ++ssbo_index;
            }
        }
    }
    {
        Profile::Scope scope{Profile::Zone::TextureBuffers};
        VideoCommon::ImageViewInOut* texture_buffer_it{delta_draw_views.data()};
        for (size_t stage = 0; stage < NUM_STAGES; ++stage) {
            if (!configured_stages[stage]) {
                continue;
            }
            const Shader::Info& info{stage_infos[stage]};
            if (!info.texture_buffer_descriptors.empty() ||
                !info.image_buffer_descriptors.empty()) {
                size_t index{};
                const auto add_buffer{[&](const auto& desc) {
                    constexpr bool is_image =
                        std::is_same_v<decltype(desc), const ImageBufferDescriptor&>;
                    for (u32 i = 0; i < desc.count; ++i) {
                        bool is_written{false};
                        if constexpr (is_image) {
                            is_written = desc.is_written;
                        }
                        ImageView& image_view{texture_cache.GetImageView(texture_buffer_it->id)};
                        PixelFormat format{image_view.format};
                        if constexpr (is_image) {
                            if (const auto explicit_format{
                                    PixelFormatFromImageFormat(desc.format)}) {
                                format = *explicit_format;
                            }
                        }
                        buffer_cache.BindGraphicsTextureBuffer(stage, index, image_view.GpuAddr(),
                                                               image_view.BufferSize(), format,
                                                               is_written, is_image);
                        ++index;
                        ++texture_buffer_it;
                    }
                }};
                buffer_cache.UnbindGraphicsTextureBuffers(stage);
                for (const auto& desc : info.texture_buffer_descriptors) {
                    add_buffer(desc);
                }
                for (const auto& desc : info.image_buffer_descriptors) {
                    add_buffer(desc);
                }
            } else {
                buffer_cache.UnbindGraphicsTextureBuffers(stage);
            }
            texture_buffer_it += Shader::NumDescriptors(info.texture_descriptors);
            texture_buffer_it += Shader::NumDescriptors(info.image_descriptors);
        }
    }
    if (regs.transform_feedback_enabled != 0 ||
        (writes_storage && scheduler.HasDeferredWaitForIdle())) {
        scheduler.RequestOutsideRenderPassOperationContext();
    }
    {
        Profile::Scope scope{Profile::Zone::UpdateBuffers};
        buffer_cache.UpdateGraphicsBuffers(is_indexed);
        buffer_cache.BindHostGeometryBuffers(is_indexed);
    }
    {
        Profile::Scope scope{Profile::Zone::DescriptorAcquire};
        guest_descriptor_queue.Acquire(scheduler, num_descriptor_entries, uses_descriptor_buffer);
    }
    RescalingPushConstant rescaling;
    RenderAreaPushConstant render_area;
    const VideoCommon::SamplerId* samplers_it{delta_samplers.data()};
    const VideoCommon::ImageViewInOut* views_it{delta_draw_views.data()};
    for (size_t stage = 0; stage < NUM_STAGES; ++stage) {
        if (!configured_stages[stage]) {
            continue;
        }
        {
            Profile::Scope scope{Profile::Zone::BindStageBuffers};
            buffer_cache.BindHostStageBuffers(stage);
        }
        const auto& info{stage_infos[stage]};
        if (!info.texture_descriptors.empty() || !info.image_descriptors.empty() ||
            !info.texture_buffer_descriptors.empty() || !info.image_buffer_descriptors.empty()) {
            Profile::Scope scope{Profile::Zone::PushDescriptors};
            PushImageDescriptors(texture_cache, guest_descriptor_queue, info, rescaling, samplers_it,
                                 views_it);
        }
        if (info.uses_render_area) {
            render_area.uses_render_area = true;
            const u32 clip_width = regs.surface_clip.width, clip_height = regs.surface_clip.height;
            const bool clip_set = clip_width != 0 && clip_height != 0;
            render_area.words = {static_cast<float>(clip_set ? clip_width : u32{regs.rt[0].width}),
                                 static_cast<float>(clip_set ? clip_height : u32{regs.rt[0].height})};
        }
    }
    if (buffer_cache.any_buffer_uploaded) {
        buffer_cache.runtime.PostCopyBarrier();
        buffer_cache.any_buffer_uploaded = false;
    }
    {
        Profile::Scope scope{Profile::Zone::RenderTargets};
        texture_cache.UpdateRenderTargets(false);
        const std::span<const VideoCommon::ImageViewInOut> view_span{delta_draw_views};
        if (!view_span.empty()) {
            texture_cache.CheckFeedbackLoop(view_span);
        }
        if (scheduler.HasFragmentBarrier() &&
            (scheduler.RenderPassHasStores() ||
             (!view_span.empty() && texture_cache.SamplesRenderTarget(view_span)))) {
            scheduler.RequestOutsideRenderPassOperationContext();
        }
    }
    if (IsBuilt() && !pipeline) {
        return false;
    }
    Profile::Scope scope{Profile::Zone::ConfigureDraw};
    return ConfigureDraw(rescaling, render_area, is_indexed);
}


const Framebuffer* GraphicsPipeline::DrawFramebuffer() const {
    return texture_cache.GetFramebuffer(color_slots);
}

bool GraphicsPipeline::ConfigureDraw(const RescalingPushConstant& rescaling,
                                     const RenderAreaPushConstant& render_area,
                                     bool is_indexed) {
    static constexpr bool reuse_descriptors = true;
    static constexpr bool reuse_draw_state = true;
    const void* const descriptor_data{guest_descriptor_queue.UpdateData()};

    VkDeviceSize descriptor_buffer_offset{};
    u32 descriptor_buffer_chunk{};
    if (descriptor_set_layout && uses_descriptor_buffer) {
        const auto* const entries = static_cast<const DescriptorUpdateEntry*>(descriptor_data);
        const bool reuse_allocation =
            reuse_descriptors &&
            last_descriptor_buffer_generation == descriptor_buffer_ring.CurrentGeneration() &&
            last_descriptor_payload.size() == num_descriptor_entries &&
            std::memcmp(last_descriptor_payload.data(), entries,
                        num_descriptor_entries * sizeof(DescriptorUpdateEntry)) == 0;
        if (reuse_allocation) {
            descriptor_buffer_offset = last_descriptor_buffer_offset;
            descriptor_buffer_chunk = last_descriptor_buffer_chunk;
            descriptor_buffer_ring.TouchFrame(scheduler);
        } else {
            const DescriptorBufferRing::Allocation alloc{
                descriptor_buffer_ring.Allocate(scheduler, descriptor_buffer_layout.size)};
            if (!alloc.host) {
                LOG_DEBUG(Render_Vulkan, "Failed to reserve descriptor memory, skipping draw");
                return false;
            }
            const bool can_diff = last_descriptor_buffer_generation == alloc.generation &&
                                  last_descriptor_payload.size() == num_descriptor_entries;
            if (last_descriptor_payload.size() != num_descriptor_entries) {
                last_descriptor_payload.resize(num_descriptor_entries);
            }
            WriteDescriptorBuffer(device, descriptor_buffer_layout, entries, alloc.host,
                                  last_descriptor_payload, last_descriptor_bytes, can_diff);
            descriptor_buffer_offset = alloc.offset;
            descriptor_buffer_chunk = alloc.chunk;
            last_descriptor_buffer_offset = alloc.offset;
            last_descriptor_buffer_chunk = alloc.chunk;
            last_descriptor_buffer_generation = alloc.generation;
        }
    }

    const Framebuffer* const framebuffer = DrawFramebuffer();
    std::shared_ptr<VkDescriptorSet> mesh_set_slot;
    if (mesh_emulation) {
        mesh_set_slot = std::make_shared<VkDescriptorSet>(VkDescriptorSet{VK_NULL_HANDLE});
        const bool before_pass{scheduler.CanRecordBeforeRenderPass(framebuffer->Handle())};
        if (!before_pass) {
            scheduler.RequestOutsideRenderPassOperationContext();
        }
        if (!IsBuilt()) {
            const auto wait_built = [this](vk::CommandBuffer) {
                RunBuild();
                std::unique_lock lock{build_mutex};
                build_condvar.wait(lock,
                                   [this] { return is_built.load(std::memory_order::relaxed); });
            };
            if (before_pass) {
                scheduler.RecordBeforeRenderPass(mesh_emulation->has_task
                                                     ? Scheduler::PrePassStage::Task
                                                     : Scheduler::PrePassStage::Mesh,
                                                 wait_built);
            } else {
                scheduler.Record(wait_built);
            }
        }
        if (before_pass) {
            const bool has_task{mesh_emulation->has_task};
            const auto program_state = [this, rescaling_data = rescaling.Data(),
                                        is_rescaling = texture_cache.IsRescaling(),
                                        uses_render_area = render_area.uses_render_area,
                                        render_area_data = render_area.words](
                                           vk::CommandBuffer cmdbuf, VkDescriptorSet set) {
                constexpr VkShaderStageFlags push_stages{VK_SHADER_STAGE_ALL_GRAPHICS |
                                                         VK_SHADER_STAGE_COMPUTE_BIT};
                struct ScalingConstants {
                    std::array<u32, 6> words;
                    f32 down_factor;
                };
                static_assert(sizeof(rescaling_data) == sizeof(ScalingConstants::words));
                static_assert(RESCALING_LAYOUT_DOWN_FACTOR_OFFSET ==
                              RESCALING_LAYOUT_WORDS_OFFSET +
                                  offsetof(ScalingConstants, down_factor));
                const f32 config_down_factor{Settings::values.resolution_info.down_factor};
                const ScalingConstants constants{
                    rescaling_data, is_rescaling ? config_down_factor : 1.0f};
                cmdbuf.PushConstants(pipeline_layout, push_stages, RESCALING_LAYOUT_WORDS_OFFSET,
                                     sizeof(constants), &constants);
                if (uses_render_area) {
                    cmdbuf.PushConstants(pipeline_layout, push_stages, RENDERAREA_LAYOUT_OFFSET,
                                         sizeof(render_area_data), &render_area_data);
                }
                cmdbuf.BindDescriptorSets(VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, set,
                                          nullptr);
            };
            const auto commit_set = [this, descriptor_data, groups = mesh_groups,
                                     set_slot = mesh_set_slot, has_task]() -> VkDescriptorSet {
                if (!pipeline || !mesh_compute_pipeline || groups == 0 ||
                    (has_task && (!task_compute_pipeline || !distribution_pipeline))) {
                    return VK_NULL_HANDLE;
                }
                const VkDescriptorSet set{descriptor_allocator.Commit()};
                device.GetLogical().UpdateDescriptorSet(set, descriptor_update_template,
                                                        descriptor_data);
                *set_slot = set;
                return set;
            };
            if (!has_task) {
                scheduler.RecordBeforeRenderPass(
                    Scheduler::PrePassStage::Mesh,
                    [this, commit_set, program_state, groups = mesh_groups](vk::CommandBuffer cmdbuf) {
                        const VkDescriptorSet set{commit_set()};
                        if (!set) {
                            return;
                        }
                        cmdbuf.BindPipeline(VK_PIPELINE_BIND_POINT_COMPUTE, *mesh_compute_pipeline);
                        program_state(cmdbuf, set);
                        cmdbuf.Dispatch(groups, 1, 1);
                    });
            } else {
                scheduler.RecordBeforeRenderPass(
                    Scheduler::PrePassStage::Task,
                    [this, commit_set, program_state, groups = mesh_groups](vk::CommandBuffer cmdbuf) {
                        const VkDescriptorSet set{commit_set()};
                        if (!set) {
                            return;
                        }
                        cmdbuf.BindPipeline(VK_PIPELINE_BIND_POINT_COMPUTE, *task_compute_pipeline);
                        program_state(cmdbuf, set);
                        cmdbuf.Dispatch(groups, 1, 1);
                    });
                scheduler.RecordBeforeRenderPass(
                    Scheduler::PrePassStage::Distribution,
                    [this, groups = mesh_groups, capacity = mesh_capacity,
                     task_buffers = mesh_task_buffers, set_slot = mesh_set_slot](
                        vk::CommandBuffer cmdbuf) {
                        if (!*set_slot) {
                            return;
                        }
                        const VkDescriptorSet distribution_set{distribution_allocator.Commit()};
                        std::array<VkDescriptorBufferInfo, 4> buffer_infos{};
                        std::array<VkWriteDescriptorSet, 4> writes{};
                        for (u32 binding = 0; binding < 4; ++binding) {
                            buffer_infos[binding] = {
                                .buffer = task_buffers[binding].buffer,
                                .offset = task_buffers[binding].offset,
                                .range = task_buffers[binding].size,
                            };
                            writes[binding] = {
                                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                .pNext = nullptr,
                                .dstSet = distribution_set,
                                .dstBinding = binding,
                                .dstArrayElement = 0,
                                .descriptorCount = 1,
                                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                .pImageInfo = nullptr,
                                .pBufferInfo = &buffer_infos[binding],
                                .pTexelBufferView = nullptr,
                            };
                        }
                        device.GetLogical().UpdateDescriptorSets(writes, {});
                        const Shader::Backend::SPIRV::MeshEmulationDistributionConstants constants{
                            .tasks = groups,
                            .payload_words = mesh_emulation->payload_stride,
                            .capacity_words = capacity,
                            .block_words = mesh_emulation->block_words,
                            .vertices_per_group = MeshEmulationVerticesPerGroup(),
                            .max_groups = device.GetMaxComputeWorkGroupCount()[0],
                        };
                        cmdbuf.BindPipeline(VK_PIPELINE_BIND_POINT_COMPUTE, *distribution_pipeline);
                        cmdbuf.BindDescriptorSets(VK_PIPELINE_BIND_POINT_COMPUTE,
                                                  *distribution_layout, 0, distribution_set,
                                                  nullptr);
                        cmdbuf.PushConstants(*distribution_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                                             sizeof(constants), &constants);
                        cmdbuf.Dispatch(1, 1, 1);
                    });
                scheduler.RecordBeforeRenderPass(
                    Scheduler::PrePassStage::Mesh,
                    [this, program_state, task_buffers = mesh_task_buffers,
                     set_slot = mesh_set_slot](vk::CommandBuffer cmdbuf) {
                        if (!*set_slot) {
                            return;
                        }
                        cmdbuf.BindPipeline(VK_PIPELINE_BIND_POINT_COMPUTE, *mesh_compute_pipeline);
                        program_state(cmdbuf, *set_slot);
                        cmdbuf.DispatchIndirect(task_buffers[2].buffer, task_buffers[2].offset);
                    });
            }
        } else {
            scheduler.Record([this, descriptor_data, groups = mesh_groups, capacity = mesh_capacity,
                              task_buffers = mesh_task_buffers, set_slot = mesh_set_slot,
                              rescaling_data = rescaling.Data(), is_rescaling = texture_cache.IsRescaling(),
                              uses_render_area = render_area.uses_render_area,
                              render_area_data = render_area.words](vk::CommandBuffer cmdbuf) {
                const bool has_task{mesh_emulation->has_task};
                if (!pipeline || !mesh_compute_pipeline || groups == 0 ||
                    (has_task && (!task_compute_pipeline || !distribution_pipeline))) {
                    return;
                }
                const VkDescriptorSet descriptor_set{descriptor_allocator.Commit()};
                device.GetLogical().UpdateDescriptorSet(descriptor_set, descriptor_update_template,
                                                        descriptor_data);
                *set_slot = descriptor_set;
                const auto bind_program_state = [&] {
                    constexpr VkShaderStageFlags push_stages{VK_SHADER_STAGE_ALL_GRAPHICS |
                                                             VK_SHADER_STAGE_COMPUTE_BIT};
                    struct ScalingConstants {
                        std::array<u32, 6> words;
                        f32 down_factor;
                    };
                    static_assert(sizeof(rescaling_data) == sizeof(ScalingConstants::words));
                    static_assert(RESCALING_LAYOUT_DOWN_FACTOR_OFFSET ==
                                  RESCALING_LAYOUT_WORDS_OFFSET +
                                      offsetof(ScalingConstants, down_factor));
                    const f32 config_down_factor{Settings::values.resolution_info.down_factor};
                    const ScalingConstants constants{
                        rescaling_data, is_rescaling ? config_down_factor : 1.0f};
                    cmdbuf.PushConstants(pipeline_layout, push_stages, RESCALING_LAYOUT_WORDS_OFFSET,
                                         sizeof(constants), &constants);
                    if (uses_render_area) {
                        cmdbuf.PushConstants(pipeline_layout, push_stages, RENDERAREA_LAYOUT_OFFSET,
                                             sizeof(render_area_data), &render_area_data);
                    }
                    cmdbuf.BindDescriptorSets(VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0,
                                              descriptor_set, nullptr);
                };
                const auto memory_barrier = [&](VkAccessFlags src_access, VkAccessFlags dst_access,
                                                VkPipelineStageFlags src_stages,
                                                VkPipelineStageFlags dst_stages) {
                    const VkMemoryBarrier barrier{
                        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                        .pNext = nullptr,
                        .srcAccessMask = src_access,
                        .dstAccessMask = dst_access,
                    };
                    cmdbuf.PipelineBarrier(src_stages, dst_stages, 0, barrier);
                };
                memory_barrier(VK_ACCESS_MEMORY_WRITE_BIT,
                               VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                               vk::PIPELINE_STAGE_GRAPHICS_COMPUTE_TRANSFER,
                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
                if (!has_task) {
                    cmdbuf.BindPipeline(VK_PIPELINE_BIND_POINT_COMPUTE, *mesh_compute_pipeline);
                    bind_program_state();
                    cmdbuf.Dispatch(groups, 1, 1);
                    memory_barrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                                   VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                   VK_PIPELINE_STAGE_VERTEX_SHADER_BIT);
                    return;
                }
                cmdbuf.BindPipeline(VK_PIPELINE_BIND_POINT_COMPUTE, *task_compute_pipeline);
                bind_program_state();
                cmdbuf.Dispatch(groups, 1, 1);
                memory_barrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
                const VkDescriptorSet distribution_set{distribution_allocator.Commit()};
                std::array<VkDescriptorBufferInfo, 4> buffer_infos{};
                std::array<VkWriteDescriptorSet, 4> writes{};
                for (u32 binding = 0; binding < 4; ++binding) {
                    buffer_infos[binding] = {
                        .buffer = task_buffers[binding].buffer,
                        .offset = task_buffers[binding].offset,
                        .range = task_buffers[binding].size,
                    };
                    writes[binding] = {
                        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                        .pNext = nullptr,
                        .dstSet = distribution_set,
                        .dstBinding = binding,
                        .dstArrayElement = 0,
                        .descriptorCount = 1,
                        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                        .pImageInfo = nullptr,
                        .pBufferInfo = &buffer_infos[binding],
                        .pTexelBufferView = nullptr,
                    };
                }
                device.GetLogical().UpdateDescriptorSets(writes, {});
                const Shader::Backend::SPIRV::MeshEmulationDistributionConstants constants{
                    .tasks = groups,
                    .payload_words = mesh_emulation->payload_stride,
                    .capacity_words = capacity,
                    .block_words = mesh_emulation->block_words,
                    .vertices_per_group = MeshEmulationVerticesPerGroup(),
                    .max_groups = device.GetMaxComputeWorkGroupCount()[0],
                };
                cmdbuf.BindPipeline(VK_PIPELINE_BIND_POINT_COMPUTE, *distribution_pipeline);
                cmdbuf.BindDescriptorSets(VK_PIPELINE_BIND_POINT_COMPUTE, *distribution_layout, 0,
                                          distribution_set, nullptr);
                cmdbuf.PushConstants(*distribution_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                                     sizeof(constants), &constants);
                cmdbuf.Dispatch(1, 1, 1);
                memory_barrier(VK_ACCESS_SHADER_WRITE_BIT,
                               VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT |
                                   VK_ACCESS_HOST_READ_BIT,
                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                                   VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_HOST_BIT);
                cmdbuf.BindPipeline(VK_PIPELINE_BIND_POINT_COMPUTE, *mesh_compute_pipeline);
                bind_program_state();
                cmdbuf.DispatchIndirect(task_buffers[2].buffer, task_buffers[2].offset);
                memory_barrier(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                               VK_PIPELINE_STAGE_VERTEX_SHADER_BIT);
            });
        }
    }
    scheduler.RequestRenderpass(framebuffer);
    if (writes_storage) {
        scheduler.NoteRenderPassStores();
    }
    if (maxwell3d->regs.zeta_enable != 0 &&
        (maxwell3d->regs.depth_write_enabled != 0 || maxwell3d->regs.stencil_enable != 0)) {
        scheduler.NoteDepthStencilWrite();
    }
    if (!IsBuilt()) {
        const auto& regs{maxwell3d->regs};
        const auto& draw_state{maxwell3d->draw_manager.draw_state};
        const GPUVAddr rt0_addr{regs.rt[0].Address()};
        const u32 rt0_w{regs.rt[0].width};
        const u32 rt0_h{regs.rt[0].height};
        const u32 elem_count{draw_state.draw_element_count};
        const u32 inst_count{draw_state.instance_count + 1};
        const u32 zeta{regs.zeta_enable};
        const u32 num_rt{static_cast<u32>(NumAttachments(key.state))};
        const bool mesh{IsMeshPipeline()};
        const bool indirect{elem_count == 0 && !mesh};
        scheduler.Record([this, rt0_addr, rt0_w, rt0_h, elem_count, inst_count, is_indexed,
                          indirect, zeta, num_rt, mesh](vk::CommandBuffer) {
            const auto begin = std::chrono::steady_clock::now();
            RunBuild();
            {
                std::unique_lock lock{build_mutex};
                build_condvar.wait(lock,
                                   [this] { return is_built.load(std::memory_order::relaxed); });
            }
            const std::string details = fmt::format(
                " (rt0={:#x} {}x{} elems={} inst={} {}{} zeta={} rts={}{})", rt0_addr, rt0_w,
                rt0_h, elem_count, inst_count, is_indexed ? "indexed" : "array",
                indirect ? "-indirect" : "", zeta, num_rt, mesh ? " mesh" : "");
            ReportPipelineBuildWait("Graphics", key.Hash(), begin, details);
        });
    }
    const bool is_rescaling{texture_cache.IsRescaling()};
    const bool update_rescaling{scheduler.UpdateRescaling(is_rescaling)};
    const bool bind_pipeline{scheduler.UpdateGraphicsPipeline(this)};
    const bool bind_descriptor_buffer{
        descriptor_set_layout && uses_descriptor_buffer &&
        scheduler.UpdateDescriptorBufferChunk(descriptor_buffer_chunk)};

    if (bind_pipeline && GPU::Logging::IsActive() &&
        Settings::values.gpu_log_vulkan_calls.GetValue()) {
        const std::string pipeline_info = fmt::format("hash={:#016x}", key.Hash());
        GPU::Logging::GPULogger::GetInstance().LogPipelineBind(false, pipeline_info);
    }

    const u64 recording_epoch = scheduler.RecordingEpoch();
    const bool same_draw_state = reuse_draw_state && !mesh_emulation && !bind_pipeline &&
                                 last_configure_recording_epoch == recording_epoch;
    bool update_descriptors = true;
    if (descriptor_set_layout && !uses_descriptor_buffer &&
        (!uses_push_descriptor || (reuse_draw_state && !mesh_emulation))) {
        const auto* const entries = static_cast<const DescriptorUpdateEntry*>(descriptor_data);
        update_descriptors =
            !reuse_descriptors || bind_pipeline ||
            (reuse_draw_state && !same_draw_state) ||
            last_descriptor_payload.size() != num_descriptor_entries ||
            std::memcmp(last_descriptor_payload.data(), entries,
                        num_descriptor_entries * sizeof(DescriptorUpdateEntry)) != 0;
        if (update_descriptors) {
            static constexpr bool copy_payload = true;
            if (copy_payload) {
                static_assert(std::is_trivially_copyable_v<DescriptorUpdateEntry>);
                if (last_descriptor_payload.size() != num_descriptor_entries) {
                    last_descriptor_payload.resize(num_descriptor_entries);
                }
                if (num_descriptor_entries != 0) {
                    std::memcpy(last_descriptor_payload.data(), entries,
                                num_descriptor_entries * sizeof(DescriptorUpdateEntry));
                }
            } else {
                last_descriptor_payload.assign(entries, entries + num_descriptor_entries);
            }
        }
    }
    if (descriptor_set_layout && !uses_descriptor_buffer &&
        (update_descriptors || mesh_emulation)) {
        scheduler.InvalidateDescriptorBuffer();
    }
    const auto rescaling_data = rescaling.Data();
    const auto rectangles = rescaling.RectangleTextures();
    const bool push_rescaling = !same_draw_state || !has_pushed_rescaling ||
                                last_rescaling_words != rescaling_data;
    const bool push_rectangles = num_textures != 0 &&
                                 (!same_draw_state || last_rectangle_words != rectangles);
    const bool push_render_area = render_area.uses_render_area &&
                                  (!same_draw_state || !last_uses_render_area ||
                                   last_render_area_words != render_area.words);
    if (reuse_draw_state) {
        last_configure_recording_epoch = recording_epoch;
        last_rescaling_words = rescaling_data;
        last_rectangle_words = rectangles;
        has_pushed_rescaling = true;
        last_render_area_words = render_area.words;
        last_uses_render_area = render_area.uses_render_area;
    }
    const bool set_descriptor_offset =
        !VideoCommon::Nx2GpuSide::On(VideoCommon::Nx2GpuSide::Opt::DrawState) ||
        !same_draw_state || bind_descriptor_buffer ||
        last_bound_descriptor_offset != descriptor_buffer_offset ||
        last_bound_descriptor_chunk != descriptor_buffer_chunk;
    last_bound_descriptor_offset = descriptor_buffer_offset;
    last_bound_descriptor_chunk = descriptor_buffer_chunk;
    if (VideoCommon::Nx2GpuSide::On(VideoCommon::Nx2GpuSide::Opt::DrawState) &&
        !mesh_emulation && !bind_pipeline && !bind_descriptor_buffer && !push_rescaling &&
        !update_rescaling && !push_render_area && !push_rectangles &&
        (!descriptor_set_layout ||
         (uses_descriptor_buffer ? !set_descriptor_offset : !update_descriptors))) {
        return true;
    }
    const VkDescriptorSet bindless_set = bindless_table ? bindless_table->Set() : VkDescriptorSet{};
    scheduler.Record([this, descriptor_data, bind_pipeline, update_descriptors,
                      set_descriptor_offset,
                      descriptor_buffer_offset, descriptor_buffer_chunk, bind_descriptor_buffer,
                      mesh_set_slot, bindless_set, rescaling_data, is_rescaling, update_rescaling,
                      push_rescaling, push_render_area, push_rectangles, rectangles,
                      uses_render_area = render_area.uses_render_area,
                      render_area_data = render_area.words](vk::CommandBuffer cmdbuf) {
        const VkPipeline host_pipeline = Handle();
        if (!host_pipeline) {
            scheduler.SetGraphicsPipelineMissing(true);
            return;
        }
        if (bind_descriptor_buffer) {
            const VkDescriptorBufferBindingInfoEXT binding_info{
                descriptor_buffer_ring.BindingInfo(descriptor_buffer_chunk)};
            cmdbuf.BindDescriptorBuffersEXT(binding_info);
        }
        if (bind_pipeline) {
            scheduler.SetGraphicsPipelineMissing(false);
            cmdbuf.BindPipeline(VK_PIPELINE_BIND_POINT_GRAPHICS, host_pipeline);
        }
        const VkShaderStageFlags push_stages =
            mesh_emulation ? VK_SHADER_STAGE_ALL_GRAPHICS | VK_SHADER_STAGE_COMPUTE_BIT
            : IsMeshPipeline()
                ? VK_SHADER_STAGE_ALL_GRAPHICS | VK_SHADER_STAGE_TASK_BIT_EXT |
                      VK_SHADER_STAGE_MESH_BIT_EXT
                : VK_SHADER_STAGE_ALL_GRAPHICS;
        const bool combined_rescaling =
            VideoCommon::Nx2GpuSide::On(VideoCommon::Nx2GpuSide::Opt::DrawState) &&
            push_rescaling && update_rescaling && push_stages == VK_SHADER_STAGE_ALL_GRAPHICS &&
            !mesh_emulation;
        if (combined_rescaling) {
            struct ScalingConstants {
                std::array<u32, 6> words;
                f32 down_factor;
            };
            static_assert(RESCALING_LAYOUT_DOWN_FACTOR_OFFSET ==
                          RESCALING_LAYOUT_WORDS_OFFSET + offsetof(ScalingConstants, down_factor));
            const ScalingConstants constants{
                rescaling_data, is_rescaling ? Settings::values.resolution_info.down_factor : 1.0f};
            cmdbuf.PushConstants(pipeline_layout, push_stages, RESCALING_LAYOUT_WORDS_OFFSET,
                                 sizeof(constants), &constants);
        } else if (push_rescaling) {
            cmdbuf.PushConstants(pipeline_layout, push_stages, RESCALING_LAYOUT_WORDS_OFFSET,
                                 sizeof(rescaling_data), rescaling_data.data());
        }
        if (!combined_rescaling && (update_rescaling || mesh_emulation)) {
            const f32 config_down_factor{Settings::values.resolution_info.down_factor};
            const f32 scale_down_factor{is_rescaling ? config_down_factor : 1.0f};
            cmdbuf.PushConstants(pipeline_layout, VK_SHADER_STAGE_ALL_GRAPHICS,
                                 RESCALING_LAYOUT_DOWN_FACTOR_OFFSET, sizeof(scale_down_factor),
                                 &scale_down_factor);
        }
        if (uses_render_area && push_render_area) {
            cmdbuf.PushConstants(pipeline_layout, VK_SHADER_STAGE_ALL_GRAPHICS,
                                 RENDERAREA_LAYOUT_OFFSET, sizeof(render_area_data),
                                 &render_area_data);
        }
        if (push_rectangles) {
            cmdbuf.PushConstants(pipeline_layout, push_stages,
                                 Shader::Backend::SPIRV::RECTANGLE_TEXTURES_OFFSET,
                                 sizeof(rectangles), rectangles.data());
        }
        [&] {
            if (!descriptor_set_layout) {
                return;
            }
            if (mesh_emulation) {
                if (mesh_set_slot && *mesh_set_slot) {
                    cmdbuf.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 0,
                                              *mesh_set_slot, nullptr);
                }
                return;
            }
            if (uses_descriptor_buffer) {
                if (!set_descriptor_offset) {
                    return;
                }
                const u32 buffer_index{};
                cmdbuf.SetDescriptorBufferOffsetsEXT(VK_PIPELINE_BIND_POINT_GRAPHICS,
                                                     pipeline_layout, 0, buffer_index,
                                                     descriptor_buffer_offset);
            } else if (uses_push_descriptor) {
                if (update_descriptors) {
                    cmdbuf.PushDescriptorSetWithTemplateKHR(descriptor_update_template,
                                                             pipeline_layout, 0, descriptor_data);
                }
            } else if (update_descriptors) {
                const VkDescriptorSet descriptor_set{descriptor_allocator.Commit()};
                const vk::Device& dev{device.GetLogical()};
                dev.UpdateDescriptorSet(descriptor_set, descriptor_update_template,
                                        descriptor_data);
                cmdbuf.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 0,
                                          descriptor_set, nullptr);
            }
        }();
        if (bindless_set != VK_NULL_HANDLE) {
            cmdbuf.BindDescriptorSets(VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout,
                                      Shader::BINDLESS_SET, bindless_set, nullptr);
        }
    });
    return true;
}

GraphicsPipeline::~GraphicsPipeline() {
    if (library_parts_task) {
        std::scoped_lock lock{library_parts_task->mutex};
        library_parts_task->cancelled = true;
    }
}

void GraphicsPipeline::QueueLibraryParts(RenderPassCache& render_pass_cache) {
    library_parts_task = std::make_shared<LibraryPartsTask>();
    library_part_workers->QueueWork([this, task = library_parts_task, builds = build_workers,
                                     &render_pass_cache] {
        for (int attempt = 0; attempt < 200 && builds && builds->PendingWork() != 0; ++attempt) {
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        std::scoped_lock lock{task->mutex};
        if (task->cancelled) {
            return;
        }
        for (size_t stage = 0; stage < NUM_STAGES; ++stage) {
            modules[stage] = *shader_set->modules[stage];
        }
        const auto begin = std::chrono::steady_clock::now();
        VkRenderPass render_pass{};
        if (const VkResult result =
                render_pass_cache.TryGet(MakeRenderPassKey(key.state, device), render_pass);
            result == VK_SUCCESS) {
            try {
                MakePipeline(render_pass, true);
            } catch (const vk::Exception& exception) {
                LOG_DEBUG(Render_Vulkan, "Graphics pipeline library parts not compiled: {}",
                          exception.what());
            }
        } else {
            LOG_DEBUG(Render_Vulkan, "Graphics pipeline library render pass creation failed: {}",
                      string_VkResult(result));
        }
        modules = {};
        ReportLibraryBuild(LibraryBuild::Parts, std::chrono::steady_clock::now() - begin);
    });
}

void GraphicsPipeline::MakePipeline(VkRenderPass render_pass, bool parts_only) {
    if (IsMeshPipeline() && !device.IsExtMeshShaderSupported() && !mesh_emulation) {
        return;
    }
    if (mesh_emulation) {
        const VkPipelineShaderStageRequiredSubgroupSizeCreateInfoEXT compute_subgroup_size_ci{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO_EXT,
            .pNext = nullptr,
            .requiredSubgroupSize = GuestWarpSize,
        };
        const auto make_compute = [&](VkShaderModule module, VkPipelineLayout layout,
                                      const Shader::Info* info) {
            const bool uses_warp_ops{info && (info->uses_subgroup_vote ||
                                              info->uses_subgroup_invocation_id ||
                                              info->uses_subgroup_shuffles ||
                                              info->uses_subgroup_mask ||
                                              info->uses_quad_shuffles || info->uses_fswzadd)};
            const bool force_warp_size{uses_warp_ops && device.IsExtSubgroupSizeControlSupported() &&
                                       device.IsGuestWarpSizeSupported(VK_SHADER_STAGE_COMPUTE_BIT)};
            return device.GetLogical().CreateComputePipeline(
                VkComputePipelineCreateInfo{
                    .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                    .pNext = nullptr,
                    .flags = 0,
                    .stage{
                        .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                        .pNext = force_warp_size ? &compute_subgroup_size_ci : nullptr,
                        .flags = 0,
                        .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                        .module = module,
                        .pName = "main",
                        .pSpecializationInfo = nullptr,
                    },
                    .layout = layout,
                    .basePipelineHandle = nullptr,
                    .basePipelineIndex = 0,
                },
                *pipeline_cache);
        };
        mesh_vertex_module = BuildShader(device, mesh_emulation->vertex_spirv);
        mesh_compute_pipeline = make_compute(modules[mesh_emulation->mesh_stage],
                                             pipeline_layout,
                                             &stage_infos[mesh_emulation->mesh_stage]);
        if (mesh_emulation->has_task) {
            task_compute_pipeline =
                make_compute(modules[0], pipeline_layout, &stage_infos[0]);
            distribution_module = BuildShader(device, mesh_emulation->distribution_spirv);
            distribution_pipeline =
                make_compute(*distribution_module, *distribution_layout, nullptr);
        }
    }
    FixedPipelineState::DynamicState dynamic{};
    if (!key.state.extended_dynamic_state) {
        dynamic = key.state.dynamic_state;
    } else {
        dynamic.raw1 = key.state.dynamic_state.raw1;
    }
    std::array<VkVertexInputBindingDescription, Maxwell::NumVertexArrays> vertex_bindings;
    std::array<VkVertexInputBindingDivisorDescriptionEXT, Maxwell::NumVertexArrays>
        vertex_binding_divisors;
    std::array<VkVertexInputAttributeDescription, std::tuple_size_v<decltype(key.state.attributes)>>
        vertex_attributes;
    u32 vertex_binding_count{};
    u32 vertex_divisor_count{};
    u32 vertex_attribute_count{};
    if (!key.state.dynamic_vertex_input) {
        const size_t num_vertex_arrays = (std::min)(
            Maxwell::NumVertexArrays, static_cast<size_t>(device.GetMaxVertexInputBindings()));
        for (size_t index = 0; index < num_vertex_arrays; ++index) {
            const bool instanced = key.state.binding_divisors[index] != 0;
            const auto rate =
                instanced ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX;
            vertex_bindings[vertex_binding_count++] = {
                .binding = static_cast<u32>(index),
                .stride = key.state.vertex_strides[index],
                .inputRate = rate,
            };
            if (instanced) {
                vertex_binding_divisors[vertex_divisor_count++] = {
                    .binding = static_cast<u32>(index),
                    .divisor = key.state.binding_divisors[index],
                };
            }
        }
        for (size_t index = 0; index < key.state.attributes.size(); ++index) {
            const auto& attribute = key.state.attributes[index];
            if (!attribute.enabled || !stage_infos[0].loads.Generic(index)) {
                continue;
            }
            vertex_attributes[vertex_attribute_count++] = {
                .location = static_cast<u32>(index),
                .binding = attribute.buffer,
                .format = MaxwellToVK::VertexFormat(device, attribute.Type(), attribute.Size(),
                                                   attribute.bgra != 0),
                .offset = attribute.offset,
            };
        }
    }
    ASSERT(vertex_attribute_count <= device.GetMaxVertexInputAttributes());

    VkPipelineVertexInputStateCreateInfo vertex_input_ci{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .vertexBindingDescriptionCount = vertex_binding_count,
        .pVertexBindingDescriptions = vertex_bindings.data(),
        .vertexAttributeDescriptionCount = vertex_attribute_count,
        .pVertexAttributeDescriptions = vertex_attributes.data(),
    };
    const VkPipelineVertexInputDivisorStateCreateInfoEXT input_divisor_ci{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_DIVISOR_STATE_CREATE_INFO_EXT,
        .pNext = nullptr,
        .vertexBindingDivisorCount = vertex_divisor_count,
        .pVertexBindingDivisors = vertex_binding_divisors.data(),
    };
    if (vertex_divisor_count != 0) {
        vertex_input_ci.pNext = &input_divisor_ci;
    }
    const bool has_tess_stages = !IsMeshPipeline() && (modules[1] || modules[2]);
    auto input_assembly_topology = MaxwellToVK::PrimitiveTopology(device, key.state.topology);
    if (input_assembly_topology == VK_PRIMITIVE_TOPOLOGY_PATCH_LIST) {
        if (!has_tess_stages) {
            LOG_WARNING(Render_Vulkan, "Patch topology used without tessellation, using points");
            input_assembly_topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
        }
    } else {
        if (has_tess_stages) {
            LOG_WARNING(Render_Vulkan,
                        "Patch topology not used with tessellation, using patch list");
            input_assembly_topology = VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;
        }
    }
    const VkPipelineInputAssemblyStateCreateInfo input_assembly_ci{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .topology = input_assembly_topology,
        .primitiveRestartEnable =
        device.IsMoltenVK() ? VK_TRUE :
        (dynamic.primitive_restart_enable != 0 &&
                ((input_assembly_topology != VK_PRIMITIVE_TOPOLOGY_PATCH_LIST &&
                  device.IsTopologyListPrimitiveRestartSupported()) ||
                 SupportsPrimitiveRestart(input_assembly_topology) ||
                 (input_assembly_topology == VK_PRIMITIVE_TOPOLOGY_PATCH_LIST &&
                  device.IsPatchListPrimitiveRestartSupported()))
            ? VK_TRUE
            : VK_FALSE),
    };
    const VkPipelineTessellationStateCreateInfo tessellation_ci{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .patchControlPoints = std::min(key.state.patch_control_points_minus_one.Value() + 1,
                                       device.GetMaxTessellationPatchSize()),
    };
    std::array<VkViewportSwizzleNV, Maxwell::NumViewports> swizzles;
    std::ranges::transform(key.state.viewport_swizzles, swizzles.begin(), UnpackViewportSwizzle);
    VkPipelineViewportSwizzleStateCreateInfoNV swizzle_ci{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_SWIZZLE_STATE_CREATE_INFO_NV,
        .pNext = nullptr,
        .flags = 0,
        .viewportCount = Maxwell::NumViewports,
        .pViewportSwizzles = swizzles.data(),
    };
    VkPipelineViewportDepthClipControlCreateInfoEXT ndc_info{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_DEPTH_CLIP_CONTROL_CREATE_INFO_EXT,
        .pNext = nullptr,
        .negativeOneToOne = key.state.ndc_minus_one_to_one.Value() != 0 ? VK_TRUE : VK_FALSE,
    };
    const u32 num_viewports = std::min<u32>(device.GetMaxViewports(), Maxwell::NumViewports);
    VkPipelineViewportStateCreateInfo viewport_ci{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .viewportCount = num_viewports,
        .pViewports = nullptr,
        .scissorCount = num_viewports,
        .pScissors = nullptr,
    };
    if (device.IsNvViewportSwizzleSupported()) {
        swizzle_ci.pNext = std::exchange(viewport_ci.pNext, &swizzle_ci);
    }
    if (device.IsExtDepthClipControlSupported()) {
        ndc_info.pNext = std::exchange(viewport_ci.pNext, &ndc_info);
    }
    VkPipelineRasterizationStateCreateInfo rasterization_ci{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .depthClampEnable =
        static_cast<VkBool32>(dynamic.depth_clamp_disabled == 0 ? VK_TRUE : VK_FALSE),
        .rasterizerDiscardEnable =
        static_cast<VkBool32>(dynamic.rasterize_enable == 0 ? VK_TRUE : VK_FALSE),
        .polygonMode =
        MaxwellToVK::PolygonMode(FixedPipelineState::UnpackPolygonMode(key.state.polygon_mode)),
        .cullMode = static_cast<VkCullModeFlags>(
            dynamic.cull_enable ? MaxwellToVK::CullFace(dynamic.CullFace()) : VK_CULL_MODE_NONE),
        .frontFace = MaxwellToVK::FrontFace(dynamic.FrontFace()),
        .depthBiasEnable = (dynamic.depth_bias_enable != 0 ? VK_TRUE : VK_FALSE),
        .depthBiasConstantFactor = 0.0f,
        .depthBiasClamp = 0.0f,
        .depthBiasSlopeFactor = 0.0f,
        .lineWidth = 1.0f,
    };
    const bool smooth_lines_supported =
        device.IsExtLineRasterizationSupported() && device.SupportsSmoothLines();
    const bool stippled_lines_supported =
        device.IsExtLineRasterizationSupported() && device.SupportsStippledRectangularLines();
    VkPipelineRasterizationLineStateCreateInfoEXT line_state{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_LINE_STATE_CREATE_INFO_EXT,
        .pNext = nullptr,
        .lineRasterizationMode = key.state.smooth_lines != 0 && smooth_lines_supported
                                     ? VK_LINE_RASTERIZATION_MODE_RECTANGULAR_SMOOTH_EXT
                                     : VK_LINE_RASTERIZATION_MODE_RECTANGULAR_EXT,
        .stippledLineEnable =
            (dynamic.line_stipple_enable && stippled_lines_supported) ? VK_TRUE : VK_FALSE,
        .lineStippleFactor = key.state.line_stipple_factor,
        .lineStipplePattern = static_cast<uint16_t>(key.state.line_stipple_pattern),
    };
    VkPipelineRasterizationConservativeStateCreateInfoEXT conservative_raster{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_CONSERVATIVE_STATE_CREATE_INFO_EXT,
        .pNext = nullptr,
        .flags = 0,
        .conservativeRasterizationMode = key.state.conservative_raster_enable != 0
                                             ? VK_CONSERVATIVE_RASTERIZATION_MODE_OVERESTIMATE_EXT
                                             : VK_CONSERVATIVE_RASTERIZATION_MODE_DISABLED_EXT,
        .extraPrimitiveOverestimationSize = 0.0f,
    };
    const bool supports_provoking_first_mode = device.SupportsProvokingVertexFirstMode();
    const bool supports_provoking_last_mode = device.SupportsProvokingVertexLastMode();
    const bool requested_provoking_last_mode = key.state.provoking_vertex_last != 0;
    const VkProvokingVertexModeEXT provoking_vertex_mode =
        requested_provoking_last_mode
            ? (supports_provoking_last_mode ? VK_PROVOKING_VERTEX_MODE_LAST_VERTEX_EXT
                                            : VK_PROVOKING_VERTEX_MODE_FIRST_VERTEX_EXT)
            : (supports_provoking_first_mode ? VK_PROVOKING_VERTEX_MODE_FIRST_VERTEX_EXT
                                             : VK_PROVOKING_VERTEX_MODE_LAST_VERTEX_EXT);
    VkPipelineRasterizationProvokingVertexStateCreateInfoEXT provoking_vertex{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_PROVOKING_VERTEX_STATE_CREATE_INFO_EXT,
        .pNext = nullptr,
        .provokingVertexMode = provoking_vertex_mode,
    };

    if (IsLine(input_assembly_topology) && device.IsExtLineRasterizationSupported()) {
        line_state.pNext = std::exchange(rasterization_ci.pNext, &line_state);
    }
    if (device.IsExtConservativeRasterizationSupported()) {
        conservative_raster.pNext = std::exchange(rasterization_ci.pNext, &conservative_raster);
    }
    if (device.IsExtProvokingVertexSupported()) {
        provoking_vertex.pNext = std::exchange(rasterization_ci.pNext, &provoking_vertex);
    }

    const bool supports_alpha_output = fragment_has_color0_output;
    const bool alpha_to_one_supported = device.SupportsAlphaToOne();
    const auto color_samples = MaxwellToVK::MsaaMode(key.state.msaa_mode);
    const auto raster_mode = MaxwellToVK::RasterSampleMode(
        device, key.state.msaa_mode, key.state.coverage_raster_mode, key.state.depth_enabled);
    const auto raster_samples = MaxwellToVK::MsaaMode(raster_mode);
    const bool mixed_samples = raster_samples > color_samples;
    VkPipelineMultisampleStateCreateInfo multisample_ci{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .rasterizationSamples = raster_samples,
        .sampleShadingEnable = !mixed_samples && Settings::values.sample_shading.GetValue() > 0,
        .minSampleShading = f32(Settings::values.sample_shading.GetValue()) / 100.0f,
        .pSampleMask = mixed_samples || color_samples > VK_SAMPLE_COUNT_1_BIT
                           ? key.state.sample_mask.data()
                           : nullptr,
        .alphaToCoverageEnable =
            supports_alpha_output && key.state.alpha_to_coverage_enabled != 0 ? VK_TRUE : VK_FALSE,
        .alphaToOneEnable = supports_alpha_output && alpha_to_one_supported &&
                           key.state.alpha_to_one_enabled != 0 ? VK_TRUE : VK_FALSE,
    };
    std::array<VkSampleLocationEXT, 16> locations{};
    VkPipelineSampleLocationsStateCreateInfoEXT sample_locations_ci{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_SAMPLE_LOCATIONS_STATE_CREATE_INFO_EXT,
        .sampleLocationsEnable = VK_TRUE,
        .sampleLocationsInfo{
            .sType = VK_STRUCTURE_TYPE_SAMPLE_LOCATIONS_INFO_EXT,
            .sampleLocationsPerPixel = raster_samples,
            .sampleLocationGridSize = {1, 1},
            .pSampleLocations = locations.data(),
        },
    };
    const auto& location_props = device.SampleLocationProperties();
    if (raster_samples > VK_SAMPLE_COUNT_1_BIT &&
        (location_props.sampleLocationSampleCounts & raster_samples) != 0 &&
        key.state.sample_locations != std::array<u32, 4>{}) {
        u32 count = raster_samples;
        bool can_use_locations = true;
        if (count == 4 && !std::ranges::all_of(key.state.sample_locations, [&](u32 word) {
                return word == key.state.sample_locations[0];
            })) {
            can_use_locations = location_props.maxSampleLocationGridSize.width >= 2 &&
                                location_props.maxSampleLocationGridSize.height >= 2;
            sample_locations_ci.sampleLocationsInfo.sampleLocationGridSize = {2, 2};
            count = 16;
        }
        if (can_use_locations) {
            for (u32 i = 0; i < count; ++i) {
                const u32 coordinates = key.state.sample_locations[i / 4] >> (8 * (i % 4));
                locations[i] = {float(coordinates & 15) / 16.0f,
                                float((coordinates >> 4) & 15) / 16.0f};
            }
            sample_locations_ci.sampleLocationsInfo.sampleLocationsCount = count;
            sample_locations_ci.pNext = std::exchange(multisample_ci.pNext, &sample_locations_ci);
        }
    }
    VkPipelineCoverageModulationStateCreateInfoNV modulation{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COVERAGE_MODULATION_STATE_CREATE_INFO_NV,
        .coverageModulationMode =
            static_cast<VkCoverageModulationModeNV>(key.state.coverage_modulation.Value()),
    };
    std::array<float, 16> modulation_table{};
    if (mixed_samples && modulation.coverageModulationMode != VK_COVERAGE_MODULATION_MODE_NONE_NV) {
        if (key.state.use_coverage_modulation_table) {
            const u32 count = raster_samples / color_samples;
            for (u32 i = 0; i < count; ++i) {
                const u32 entry = (i + 1) * 16 / count - 1;
                const u32 word = key.state.coverage_modulation_table[entry / 4];
                modulation_table[i] = float((word >> ((entry % 4) * 8)) & 0xff) / 128.0f;
            }
            modulation.coverageModulationTableEnable = VK_TRUE;
            modulation.coverageModulationTableCount = count;
            modulation.pCoverageModulationTable = modulation_table.data();
        }
        modulation.pNext = std::exchange(multisample_ci.pNext, &modulation);
    }
    VkPipelineCoverageToColorStateCreateInfoNV coverage_to_color{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COVERAGE_TO_COLOR_STATE_CREATE_INFO_NV,
        .coverageToColorEnable = VK_TRUE,
    };
    if (device.IsNvFragmentCoverageToColorSupported() && key.state.coverage_color_location_plus_one) {
        const u32 location = key.state.coverage_color_location_plus_one.Value() - 1;
        const auto format = DecodeFormat(key.state.color_formats[location]);
        switch (format) {
        case PixelFormat::R8_UINT:
        case PixelFormat::R8_SINT:
        case PixelFormat::R16_UINT:
        case PixelFormat::R16_SINT:
        case PixelFormat::R32_UINT:
        case PixelFormat::R32_SINT:
            coverage_to_color.coverageToColorLocation = location;
            coverage_to_color.pNext = std::exchange(multisample_ci.pNext, &coverage_to_color);
            break;
        default:
            break;
        }
    }
    const VkPipelineDepthStencilStateCreateInfo depth_stencil_ci{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .depthTestEnable = dynamic.depth_test_enable,
        .depthWriteEnable = dynamic.depth_write_enable,
        .depthCompareOp = dynamic.depth_test_enable
                              ? MaxwellToVK::ComparisonOp(dynamic.DepthTestFunc())
                              : VK_COMPARE_OP_ALWAYS,
        .depthBoundsTestEnable = dynamic.depth_bounds_enable && device.IsDepthBoundsSupported(),
        .stencilTestEnable = dynamic.stencil_enable,
        .front = GetStencilFaceState(dynamic.front),
        .back = GetStencilFaceState(dynamic.back),
        .minDepthBounds = f32(key.state.depth_bounds_min),
        .maxDepthBounds = f32(key.state.depth_bounds_max),
    };
    if (dynamic.depth_bounds_enable && !device.IsDepthBoundsSupported()) {
        LOG_WARNING(Render_Vulkan, "Depth bounds is enabled but not supported");
    }
    std::array<VkPipelineColorBlendAttachmentState, Maxwell::NumRenderTargets> cb_attachments;
    const size_t num_attachments{NumAttachments(key.state)};
    for (size_t index = 0; index < num_attachments; ++index) {
        static constexpr std::array mask_table{
            VK_COLOR_COMPONENT_R_BIT,
            VK_COLOR_COMPONENT_G_BIT,
            VK_COLOR_COMPONENT_B_BIT,
            VK_COLOR_COMPONENT_A_BIT,
        };
        const auto& blend{key.state.attachments[index]};
        const std::array mask{blend.Mask()};
        VkColorComponentFlags write_mask{};
        for (size_t i = 0; i < mask_table.size(); ++i) {
            write_mask |= mask[i] ? mask_table[i] : 0;
        }
        write_mask &= ColorOutputMask(index);
        cb_attachments[index] = {
            .blendEnable = blend.enable != 0,
            .srcColorBlendFactor = MaxwellToVK::BlendFactor(blend.SourceRGBFactor()),
            .dstColorBlendFactor = MaxwellToVK::BlendFactor(blend.DestRGBFactor()),
            .colorBlendOp = MaxwellToVK::BlendEquation(blend.EquationRGB()),
            .srcAlphaBlendFactor = MaxwellToVK::BlendFactor(blend.SourceAlphaFactor()),
            .dstAlphaBlendFactor = MaxwellToVK::BlendFactor(blend.DestAlphaFactor()),
            .alphaBlendOp = MaxwellToVK::BlendEquation(blend.EquationAlpha()),
            .colorWriteMask = write_mask,
        };
    }
    const VkPipelineColorBlendStateCreateInfo color_blend_ci{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .logicOpEnable = dynamic.logic_op_enable != 0,
        .logicOp = static_cast<VkLogicOp>(dynamic.logic_op.Value()),
        .attachmentCount = static_cast<u32>(num_attachments),
        .pAttachments = cb_attachments.data(),
        .blendConstants = {}
    };
    boost::container::small_vector<VkDynamicState, 35> dynamic_states{
        VK_DYNAMIC_STATE_VIEWPORT,           VK_DYNAMIC_STATE_SCISSOR,
        VK_DYNAMIC_STATE_DEPTH_BIAS,         VK_DYNAMIC_STATE_BLEND_CONSTANTS,
        VK_DYNAMIC_STATE_DEPTH_BOUNDS,       VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK,
        VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_STENCIL_REFERENCE,
        VK_DYNAMIC_STATE_LINE_WIDTH,
    };
    if (device.IsExtDepthClampControlSupported()) {
        dynamic_states.push_back(VK_DYNAMIC_STATE_DEPTH_CLAMP_RANGE_EXT);
    }
    if (key.state.extended_dynamic_state) {
        static constexpr std::array extended{
            VK_DYNAMIC_STATE_CULL_MODE_EXT,
            VK_DYNAMIC_STATE_FRONT_FACE_EXT,
            VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE_EXT,
            VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE_EXT,
            VK_DYNAMIC_STATE_DEPTH_COMPARE_OP_EXT,
            VK_DYNAMIC_STATE_DEPTH_BOUNDS_TEST_ENABLE_EXT,
            VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE_EXT,
            VK_DYNAMIC_STATE_STENCIL_OP_EXT,
            VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY_EXT,
        };
        dynamic_states.insert(dynamic_states.end(), extended.begin(), extended.end());

        dynamic_states.push_back(VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE_EXT);
    }

    if (key.state.dynamic_vertex_input) {
        dynamic_states.push_back(VK_DYNAMIC_STATE_VERTEX_INPUT_EXT);
    }

    if (key.state.extended_dynamic_state_2) {
        static constexpr std::array extended2{
            VK_DYNAMIC_STATE_DEPTH_BIAS_ENABLE_EXT,
            VK_DYNAMIC_STATE_PRIMITIVE_RESTART_ENABLE_EXT,
            VK_DYNAMIC_STATE_RASTERIZER_DISCARD_ENABLE_EXT,
        };
        dynamic_states.insert(dynamic_states.end(), extended2.begin(), extended2.end());
    }

    if (key.state.extended_dynamic_state_2_logic_op) {
        dynamic_states.push_back(VK_DYNAMIC_STATE_LOGIC_OP_EXT);
    }

    if (key.state.extended_dynamic_state_3_blend) {
        static constexpr std::array extended3{
            VK_DYNAMIC_STATE_COLOR_BLEND_ENABLE_EXT,
            VK_DYNAMIC_STATE_COLOR_BLEND_EQUATION_EXT,
            VK_DYNAMIC_STATE_COLOR_WRITE_MASK_EXT,
        };
        dynamic_states.insert(dynamic_states.end(), extended3.begin(), extended3.end());
    }

    if (!key.state.extended_dynamic_state_3_blend && key.state.color_write_enable_dynamic) {
        dynamic_states.push_back(VK_DYNAMIC_STATE_COLOR_WRITE_ENABLE_EXT);
    }

    if (key.state.extended_dynamic_state_3_enables) {
        if (device.SupportsDynamicState3DepthClampEnable()) {
            dynamic_states.push_back(VK_DYNAMIC_STATE_DEPTH_CLAMP_ENABLE_EXT);
        }
        if (device.SupportsDynamicState3LogicOpEnable()) {
            dynamic_states.push_back(VK_DYNAMIC_STATE_LOGIC_OP_ENABLE_EXT);
        }
        if (device.SupportsDynamicState3LineRasterizationMode()) {
            dynamic_states.push_back(VK_DYNAMIC_STATE_LINE_RASTERIZATION_MODE_EXT);
        }
        if (device.SupportsDynamicState3ConservativeRasterizationMode()) {
            dynamic_states.push_back(VK_DYNAMIC_STATE_CONSERVATIVE_RASTERIZATION_MODE_EXT);
        }
        if (device.SupportsDynamicState3LineStippleEnable()) {
            dynamic_states.push_back(VK_DYNAMIC_STATE_LINE_STIPPLE_ENABLE_EXT);
        }
        if (device.SupportsDynamicState3AlphaToCoverageEnable()) {
            dynamic_states.push_back(VK_DYNAMIC_STATE_ALPHA_TO_COVERAGE_ENABLE_EXT);
        }
        if (device.SupportsDynamicState3AlphaToOneEnable()) {
            dynamic_states.push_back(VK_DYNAMIC_STATE_ALPHA_TO_ONE_ENABLE_EXT);
        }
    }

    const bool is_mesh{IsMeshPipeline()};
    if (is_mesh) {
        dynamic_states.erase(std::remove_if(dynamic_states.begin(), dynamic_states.end(),
                                            [](VkDynamicState state) {
                                                return state == VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY_EXT ||
                                                       state == VK_DYNAMIC_STATE_PRIMITIVE_RESTART_ENABLE_EXT ||
                                                       state == VK_DYNAMIC_STATE_VERTEX_INPUT_EXT ||
                                                       state == VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE_EXT ||
                                                       state == VK_DYNAMIC_STATE_PATCH_CONTROL_POINTS_EXT;
                                            }),
                             dynamic_states.end());
    }
    const VkPipelineDynamicStateCreateInfo dynamic_state_ci{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .dynamicStateCount = static_cast<u32>(dynamic_states.size()),
        .pDynamicStates = dynamic_states.data(),
    };
    const VkPipelineShaderStageRequiredSubgroupSizeCreateInfoEXT subgroup_size_ci{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO_EXT,
        .pNext = nullptr,
        .requiredSubgroupSize = GuestWarpSize,
    };
    std::array<VkPipelineShaderStageCreateInfo, Maxwell::MaxShaderStage> shader_stages;
    u32 shader_stage_count{};
    for (size_t stage = 0; stage < Maxwell::MaxShaderStage; ++stage) {
        if (!modules[stage]) {
            continue;
        }
        if (mesh_emulation && mesh_emulation->has_task && stage == mesh_emulation->mesh_stage) {
            continue;
        }
        const Shader::Info& info{stage_infos[stage]};
        const bool emulated_vertex{mesh_emulation && stage == 0};
        const VkShaderStageFlagBits stage_flag{
            emulated_vertex
                ? VK_SHADER_STAGE_VERTEX_BIT
                : StageFlag(info, MaxwellToVK::ShaderStage(Shader::StageFromIndex(stage)))};
        const bool force_warp_size = !emulated_vertex && info.UsesWarpOps() &&
                                     device.IsExtSubgroupSizeControlSupported() &&
                                     device.IsGuestWarpSizeSupported(stage_flag);
        shader_stages[shader_stage_count++] = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .pNext = force_warp_size ? &subgroup_size_ci : nullptr,
            .flags = 0,
            .stage = stage_flag,
            .module = emulated_vertex ? *mesh_vertex_module : modules[stage],
            .pName = "main",
            .pSpecializationInfo = nullptr,
        };
    }
    const VkPipelineVertexInputStateCreateInfo emulation_vertex_input{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .vertexBindingDescriptionCount = 0,
        .pVertexBindingDescriptions = nullptr,
        .vertexAttributeDescriptionCount = 0,
        .pVertexAttributeDescriptions = nullptr,
    };
    const u32 emulation_corners{mesh_emulation ? mesh_emulation->primitive_vertices : 3U};
    const VkPipelineInputAssemblyStateCreateInfo emulation_input_assembly{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .topology = emulation_corners == 1   ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST
                    : emulation_corners == 2 ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST
                                             : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
        .primitiveRestartEnable = VK_FALSE,
    };
    VkPipelineCreateFlags flags{};
    if (device.IsKhrPipelineExecutablePropertiesEnabled() && Settings::values.renderer_debug.GetValue()) {
        flags |= VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR;
    }
    if (uses_descriptor_buffer) {
        flags |= VK_PIPELINE_CREATE_DESCRIPTOR_BUFFER_BIT_EXT;
    }

    const auto build_begin = std::chrono::steady_clock::now();
    const VkGraphicsPipelineCreateInfo pipeline_ci{
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .pNext = nullptr,
        .flags = flags,
        .stageCount = shader_stage_count,
        .pStages = shader_stages.data(),
        .pVertexInputState = mesh_emulation ? &emulation_vertex_input
                             : is_mesh      ? nullptr
                                            : &vertex_input_ci,
        .pInputAssemblyState = mesh_emulation ? &emulation_input_assembly
                               : is_mesh      ? nullptr
                                              : &input_assembly_ci,
        .pTessellationState = is_mesh ? nullptr : &tessellation_ci,
        .pViewportState = &viewport_ci,
        .pRasterizationState = &rasterization_ci,
        .pMultisampleState = &multisample_ci,
        .pDepthStencilState = &depth_stencil_ci,
        .pColorBlendState = &color_blend_ci,
        .pDynamicState = &dynamic_state_ci,
        .layout = pipeline_layout,
        .renderPass = render_pass,
        .subpass = 0,
        .basePipelineHandle = nullptr,
        .basePipelineIndex = 0,
    };
    if (library_cache && shader_set && !mesh_emulation) {
        try {
            if (parts_only) {
                static_cast<void>(
                    library_cache->Link(pipeline_ci, *pipeline_cache, shader_set, false));
                return;
            }
            pipeline = library_cache->Link(pipeline_ci, *pipeline_cache, shader_set, true);
        } catch (const vk::Exception& exception) {
            LOG_WARNING(Render_Vulkan, "Graphics pipeline library link failed ({}), compiling whole",
                        exception.what());
        }
    }
    if (parts_only) {
        return;
    }
    const bool linked = static_cast<bool>(pipeline);
    linked_from_parts = linked;
    const bool can_fill_parts = !linked && fill_library_parts && library_cache && shader_set &&
                                library_part_workers && !mesh_emulation;
    const bool shared_set =
        can_fill_parts && shader_set->pipelines.load(std::memory_order_relaxed) > 1;
    compiled_whole_for_library = can_fill_parts && shared_set;
    if (!linked) {
        pipeline = device.GetLogical().CreateGraphicsPipeline(pipeline_ci, *pipeline_cache);
    }
    const auto build_time = std::chrono::steady_clock::now() - build_begin;
    DriverBuildReport::Record(DriverBuildReport::Kind::Graphics, build_time);
    if (library_cache) {
        ReportLibraryBuild(linked ? LibraryBuild::Linked : LibraryBuild::Whole, build_time,
                           can_fill_parts && !shared_set);
    }

    if (GPU::Logging::IsActive()) {
        const std::string pipeline_info = fmt::format(
            "GraphicsPipeline created: stages={}, attachments={}",
            shader_stages.size(),
            color_blend_ci.attachmentCount
        );
        GPU::Logging::GPULogger::GetInstance().LogPipelineStateChange(pipeline_info);
    }
}

std::string GraphicsPipeline::StageDebugJson() const {
    static constexpr std::array<const char*, 8> kinds{
        "cbuf",           "storage_pointer", "indirect_storage_pointer", "texture_type",
        "texture_format", "texture_integer", "viewport_transform",       "replacement",
    };
    static constexpr std::array<const char*, 3> sources{"none", "translated", "stage_cache"};
    std::string out{R"(,"stages":[)"};
    bool first_stage = true;
    for (size_t stage = 0; stage < stage_debug.size(); ++stage) {
        const StageDebug& debug = stage_debug[stage];
        if (debug.spirv_hash == 0) {
            continue;
        }
        out += fmt::format(R"({}{{"stage":{},"spirv":"{:016x}","source":"{}","reads":[)",
                           first_stage ? "" : ",", stage, debug.spirv_hash,
                           sources[std::min<size_t>(debug.source, sources.size() - 1)]);
        first_stage = false;
        for (size_t index = 0; index < debug.reads.size(); ++index) {
            const StageDebug::Read& read = debug.reads[index];
            const char* const kind = read.kind < kinds.size() ? kinds[read.kind] : "unknown";
            out += fmt::format(R"({}["{}",{},{},{},"{:#x}"])", index == 0 ? "" : ",", kind,
                               read.a, read.b, read.c, read.value);
        }
        out += "]}";
    }
    out += "]";
    return out;
}

void GraphicsPipeline::Validate() {
    size_t num_images{};
    for (const auto& info : stage_infos) {
        num_images += Shader::NumDescriptors(info.texture_buffer_descriptors);
        num_images += Shader::NumDescriptors(info.image_buffer_descriptors);
        num_images += Shader::NumDescriptors(info.texture_descriptors);
        num_images += Shader::NumDescriptors(info.image_descriptors);
    }
    ASSERT(num_images == num_image_elements);
}

}
