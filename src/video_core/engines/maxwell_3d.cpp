// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <atomic>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include "common/assert.h"
#include "common/bit_util.h"
#include "common/scope_exit.h"
#include "common/settings.h"
#include "core/core.h"
#include "core/core_timing.h"
#include "video_core/dirty_flags.h"
#include "video_core/engines/maxwell_3d.h"
#include "video_core/nx2.h"
#include "video_core/gpu.h"
#include "video_core/gpu_split.h"
#include "video_core/memory_manager.h"
#include "video_core/nx2.h"
#include "video_core/nx2_fast_draw.h"
#include "video_core/nx2_perf.h"
#include "video_core/nx2_profile.h"
#include "video_core/rasterizer_interface.h"
#include "video_core/textures/texture.h"
#include "video_core/macro_dma_forward.h"
#ifdef ARCHITECTURE_x86_64
#include "video_core/macro_turing_jit.h"
#endif

namespace Tegra::Engines {

constexpr u32 MacroRegistersStart = 0xE00;

static const bool g_trace_first_method_writes = std::getenv("EDEN_NX2_3D_METHODS") != nullptr;

Maxwell3D::Maxwell3D(MemoryManager& memory_manager_)
    : draw_manager()
    , memory_manager{memory_manager_}
#ifdef ARCHITECTURE_x86_64
    , macro_engine(bool(Settings::values.disable_macro_jit))
#else
    , macro_engine(true)
#endif
    , upload_state{memory_manager, regs.upload}
{
    dirty.flags.flip();
    InitializeRegisterDefaults();
    reports_fast_draw_breaks = true;
    execution_mask.reset();
    for (size_t i = 0; i < execution_mask.size(); i++)
        execution_mask[i] = IsMethodExecutable(u32(i));
    fast_maxwell3d = VideoCommon::Nx2Perf::On(VideoCommon::Nx2Perf::Opt::Method) && !record_write_history &&
                     !g_trace_first_method_writes && !VideoCommon::Nx2Profile::FastPathsDisabled();
}

Maxwell3D::~Maxwell3D() = default;

void Maxwell3D::BindRasterizer(VideoCore::RasterizerInterface* rasterizer_) {
    rasterizer = rasterizer_;
    upload_state.BindRasterizer(rasterizer_);
}

void Maxwell3D::InitializeRegisterDefaults() {

    std::memset(&regs, 0, sizeof(regs));

    regs.sample_mask_pos = {~0u, ~0u, ~0u, ~0u};

    for (auto& viewport : regs.viewports) {
        viewport.depth_range_near = 0.0f;
        viewport.depth_range_far = 1.0f;
    }
    for (auto& viewport : regs.viewport_transform) {
        viewport.swizzle.x.Assign(Regs::ViewportSwizzle::PositiveX);
        viewport.swizzle.y.Assign(Regs::ViewportSwizzle::PositiveY);
        viewport.swizzle.z.Assign(Regs::ViewportSwizzle::PositiveZ);
        viewport.swizzle.w.Assign(Regs::ViewportSwizzle::PositiveW);
    }

    regs.blend.color_op = Regs::Blend::Equation::Add_D3D;
    regs.blend.color_source = Regs::Blend::Factor::One_D3D;
    regs.blend.color_dest = Regs::Blend::Factor::Zero_D3D;
    regs.blend.alpha_op = Regs::Blend::Equation::Add_D3D;
    regs.blend.alpha_source = Regs::Blend::Factor::One_D3D;
    regs.blend.alpha_dest = Regs::Blend::Factor::Zero_D3D;
    for (auto& blend : regs.blend_per_target) {
        blend.color_op = Regs::Blend::Equation::Add_D3D;
        blend.color_source = Regs::Blend::Factor::One_D3D;
        blend.color_dest = Regs::Blend::Factor::Zero_D3D;
        blend.alpha_op = Regs::Blend::Equation::Add_D3D;
        blend.alpha_source = Regs::Blend::Factor::One_D3D;
        blend.alpha_dest = Regs::Blend::Factor::Zero_D3D;
    }
    regs.stencil_front_op.fail = Regs::StencilOp::Op::Keep_D3D;
    regs.stencil_front_op.zfail = Regs::StencilOp::Op::Keep_D3D;
    regs.stencil_front_op.zpass = Regs::StencilOp::Op::Keep_D3D;
    regs.stencil_front_op.func = Regs::ComparisonOp::Always_GL;
    regs.stencil_front_func_mask = 0xFFFFFFFF;
    regs.stencil_front_mask = 0xFFFFFFFF;
    regs.stencil_two_side_enable = 1;
    regs.stencil_back_op.fail = Regs::StencilOp::Op::Keep_D3D;
    regs.stencil_back_op.zfail = Regs::StencilOp::Op::Keep_D3D;
    regs.stencil_back_op.zpass = Regs::StencilOp::Op::Keep_D3D;
    regs.stencil_back_op.func = Regs::ComparisonOp::Always_GL;
    regs.stencil_back_func_mask = 0xFFFFFFFF;
    regs.stencil_back_mask = 0xFFFFFFFF;

    regs.depth_test_func = Regs::ComparisonOp::Always_GL;
    regs.gl_front_face = Regs::FrontFace::CounterClockWise;
    regs.gl_cull_face = Regs::CullFace::Back;

    regs.point_size = 1.0f;

    for (auto& color_mask : regs.color_mask) {
        color_mask.R.Assign(1);
        color_mask.G.Assign(1);
        color_mask.B.Assign(1);
        color_mask.A.Assign(1);
    }

    for (auto& format : regs.vertex_attrib_format) {
        format.constant.Assign(1);
    }

    regs.rasterize_enable = 1;
    regs.color_target_mrt_enable = 1;
    regs.framebuffer_srgb = 1;
    regs.line_width_aliased = 1.0f;
    regs.line_width_smooth = 1.0f;
    regs.gl_front_face = Maxwell3D::Regs::FrontFace::ClockWise;
    regs.polygon_mode_back = Maxwell3D::Regs::PolygonMode::Fill;
    regs.polygon_mode_front = Maxwell3D::Regs::PolygonMode::Fill;

    shadow_state = regs;
}

bool Maxwell3D::IsMethodExecutable(u32 method) {
    if (method >= MacroRegistersStart) {
        return true;
    }
    switch (method) {
    case MAXWELL3D_REG_INDEX(draw.end):
    case MAXWELL3D_REG_INDEX(draw.begin):
    case MAXWELL3D_REG_INDEX(vertex_buffer.first):
    case MAXWELL3D_REG_INDEX(vertex_buffer.count):
    case MAXWELL3D_REG_INDEX(index_buffer.first):
    case MAXWELL3D_REG_INDEX(index_buffer.count):
    case MAXWELL3D_REG_INDEX(draw_inline_index):
    case MAXWELL3D_REG_INDEX(index_buffer32_subsequent):
    case MAXWELL3D_REG_INDEX(index_buffer16_subsequent):
    case MAXWELL3D_REG_INDEX(index_buffer8_subsequent):
    case MAXWELL3D_REG_INDEX(index_buffer32_first):
    case MAXWELL3D_REG_INDEX(index_buffer16_first):
    case MAXWELL3D_REG_INDEX(index_buffer8_first):
    case MAXWELL3D_REG_INDEX(inline_index_2x16.even):
    case MAXWELL3D_REG_INDEX(inline_index_4x8.index0):
    case MAXWELL3D_REG_INDEX(vertex_array_instance_first):
    case MAXWELL3D_REG_INDEX(vertex_array_instance_subsequent):
    case MAXWELL3D_REG_INDEX(draw_texture.src_y0):
    case RootTables::SelectMethod:
    case RootTables::LoadMethod:
    case MAXWELL3D_REG_INDEX(wait_for_idle):
    case MAXWELL3D_REG_INDEX(shadow_ram_control):
    case MAXWELL3D_REG_INDEX(load_mme.instruction_ptr):
    case MAXWELL3D_REG_INDEX(load_mme.instruction):
    case MAXWELL3D_REG_INDEX(load_mme.start_address):
    case MAXWELL3D_REG_INDEX(falcon[4]):
    case MAXWELL3D_REG_INDEX(const_buffer.buffer):
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 1:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 2:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 3:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 4:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 5:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 6:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 7:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 8:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 9:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 10:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 11:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 12:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 13:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 14:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 15:
    case MAXWELL3D_REG_INDEX(bind_groups[0].raw_config):
    case MAXWELL3D_REG_INDEX(bind_groups[1].raw_config):
    case MAXWELL3D_REG_INDEX(bind_groups[2].raw_config):
    case MAXWELL3D_REG_INDEX(bind_groups[3].raw_config):
    case MAXWELL3D_REG_INDEX(bind_groups[4].raw_config):
    case MAXWELL3D_REG_INDEX(topology_override):
    case MAXWELL3D_REG_INDEX(clear_surface):
    case MAXWELL3D_REG_INDEX(report_semaphore.query):
    case MAXWELL3D_REG_INDEX(render_enable.mode):
    case MAXWELL3D_REG_INDEX(clear_report_value):
    case MAXWELL3D_REG_INDEX(sync_info):
    case MAXWELL3D_REG_INDEX(launch_dma):
    case MAXWELL3D_REG_INDEX(inline_data):
    case MAXWELL3D_REG_INDEX(fragment_barrier):
    case MAXWELL3D_REG_INDEX(invalidate_texture_data_cache):
    case MAXWELL3D_REG_INDEX(tiled_cache_barrier):
        return true;
    default:
        return false;
    }
}

void Maxwell3D::ProcessMacro(Core::System& system, u32 method, const u32* base_start, u32 amount, bool is_last_call) {
    if (executing_macro == 0) {
        ASSERT((method % 2) == 0 && "Can't start macro execution by writing to the ARGS register");
        executing_macro = method;
    }

    macro_segments.emplace_back(current_dma_segment, amount);
    current_macro_dirty |= current_dirty;
    current_dirty = false;

    static const bool always_copy = std::getenv("EDEN_NX2_MACRO_COPY") != nullptr;
    if (is_last_call && macro_params.empty() && amount <= 64 && !always_copy &&
        !Settings::IsGPULevelHigh()) {
        std::array<u32, 64> parameters;
        std::copy_n(base_start, amount, parameters.begin());
        ConsumeSink(system);
        CallMacroMethod(system, executing_macro, std::span<const u32>{parameters.data(), amount});
        macro_segments.clear();
        current_macro_dirty = false;
        return;
    }
    macro_params.insert(macro_params.end(), base_start, base_start + amount);

    if (is_last_call) {
        ConsumeSink(system);
        CallMacroMethod(system, executing_macro, macro_params);
        macro_params.clear();
        macro_segments.clear();
        current_macro_dirty = false;
    }
}

void Maxwell3D::RefreshParametersImpl() {
    if (!Settings::IsGPULevelHigh()) {
        return;
    }
    size_t current_index = 0;
    for (auto& segment : macro_segments) {
        if (segment.first == 0) {
            current_index += segment.second;
            continue;
        }
        memory_manager.ReadBlock(segment.first, &macro_params[current_index],
                                 sizeof(u32) * segment.second);
        current_index += segment.second;
    }
}

u32 Maxwell3D::GetMaxCurrentVertices() {
    u32 num_vertices = 0;
    for (size_t index = 0; index < Regs::NumVertexArrays; ++index) {
        const auto& array = regs.vertex_streams[index];
        if (array.enable == 0) {
            continue;
        }
        const auto& attribute = regs.vertex_attrib_format[index];
        if (attribute.constant) {
            num_vertices = (std::max)(num_vertices, 1U);
            continue;
        }
        const auto& limit = regs.vertex_stream_limits[index];
        const GPUVAddr gpu_addr_begin = array.Address();
        const GPUVAddr gpu_addr_end = limit.Address() + 1;
        const u64 stream_size = GetNativeMacroEngine().native_turing
                                    ? regs.NativeVertexStreamSize(index)
                                    : gpu_addr_end - gpu_addr_begin;
        const u32 address_size = static_cast<u32>((std::min<u64>)(stream_size, (std::numeric_limits<u32>::max)()));
        num_vertices = (std::max)(
            num_vertices, address_size / (std::max)(attribute.SizeInBytes(), array.stride.Value()));
        break;
    }
    return num_vertices;
}

size_t Maxwell3D::EstimateIndexBufferSize() {
    GPUVAddr start_address = regs.index_buffer.StartAddress();
    auto const byte_size = regs.index_buffer.FormatSizeInBytes();
    auto const max_size = 1ull << (byte_size * CHAR_BIT);
    const u64 upper_cap = u64{GetMaxCurrentVertices()} * 4 * byte_size;
    if (GetNativeMacroEngine().native_turing) {
        return memory_manager.MaxContinuousRange(start_address, upper_cap) / byte_size;
    }
    auto const lower_cap = (std::min<u64>)(regs.index_buffer.SizeInBytes(), upper_cap);
    return std::min<size_t>(memory_manager.GetMemoryLayoutSize(start_address, byte_size * max_size) / byte_size, lower_cap);
}

u32 Maxwell3D::ProcessShadowRam(u32 method, u32 argument) {
    auto const c = shadow_state.shadow_ram_control;
    if (c == Regs::ShadowRamControl::Track || c == Regs::ShadowRamControl::TrackWithFilter)
        return shadow_state.reg_array[method] = argument;
    else if (c == Regs::ShadowRamControl::Replay)
        return shadow_state.reg_array[method];
    return argument;
}

void Maxwell3D::ConsumeSinkImpl(Core::System& system) {
    const auto control = shadow_state.shadow_ram_control;
    const bool skip_same = SkipSameValueWrites();
    const auto process = [&](u32 method, u32 value) {
        if (!skip_same || regs.reg_array[method] != value) {
            ProcessDirtyRegisters(method, value);
        }
    };
    if (control == Regs::ShadowRamControl::Track || control == Regs::ShadowRamControl::TrackWithFilter) {
        for (auto [method, value] : method_sink) {
            shadow_state.reg_array[method] = value;
            process(method, value);
        }
    } else if (control == Regs::ShadowRamControl::Replay) {
        for (auto [method, value] : method_sink)
            process(method, shadow_state.reg_array[method]);
    } else {
        for (auto [method, value] : method_sink)
            process(method, value);
    }
    method_sink.clear();
}

void Maxwell3D::ProcessDirtyRegisters(u32 method, u32 argument) {
    if (draw_manager.HasDeferredDraw() && !DrawManager::IsInstanceLoopMethod(method)) [[unlikely]] {
        draw_manager.DrawDeferred(*this, true);
    }
    if (VideoCommon::Nx2FastDraw::Enabled() && regs.reg_array[method] != argument &&
        !IsFastDrawParameter(method) &&
        !IsFastDrawCompatibleChange(method, regs.reg_array[method], argument)) {
        VideoCommon::Nx2FastDraw::Break(VideoCommon::Nx2FastDraw::Reason::Register, method);
    }
    regs.reg_array[method] = argument;
    dirty.pipeline_state_dirty |= dirty.pipeline_state_registers[method];
    if (!dirty.method_info_valid) [[unlikely]] {
        dirty.RebuildMethodInfo();
    }
    const u16 meta = dirty.method_info[method];
    const u8 first = static_cast<u8>(meta);
    const u8 second = static_cast<u8>(meta >> 8);
    if ((first | second) == 0) {
        dirty.flags[0] = true;
        return;
    }
    dirty.flags[first] = true;
    if (first != second) {
        dirty.flags[second] = true;
    }
}

namespace {

std::array<u32, Maxwell3D::Regs::NUM_REGS> MakeFastDrawParamTable() {
    using Regs = Maxwell3D::Regs;
    using Feature = VideoCommon::Nx2FastDraw::DynamicStateFeature;
    const auto feature_bit = [](Feature feature) {
        return u32{2} << static_cast<u32>(feature);
    };
    constexpr u32 always = 1;
    constexpr u32 compatible = u32{1} << 31;
    std::array<u32, Regs::NUM_REGS> table{};
    const auto mark = [&](u32 begin, u32 count, u32 required) {
        for (u32 i = 0; i < count && begin + i < table.size(); ++i) {
            table[begin + i] = required;
        }
    };
    for (u32 method = 0; method < Regs::NUM_REGS; ++method) {
        if (Maxwell3D::DrawManager::IsInstanceLoopMethod(method) ||
            Maxwell3D::IsFastDrawDeltaMethod(method) ||
            Maxwell3D::IsFastDrawVertexBuffer(method)) {
            table[method] |= always;
        }
    }
    for (const size_t method : {
             MAXWELL3D_REG_INDEX(const_buffer.size),
             MAXWELL3D_REG_INDEX(const_buffer.address_high),
             MAXWELL3D_REG_INDEX(const_buffer.address_low),
             MAXWELL3D_REG_INDEX(const_buffer.offset),
             MAXWELL3D_REG_INDEX(global_base_vertex_index),
             MAXWELL3D_REG_INDEX(global_base_instance_index),
             MAXWELL3D_REG_INDEX(vertex_id_base),
             MAXWELL3D_REG_INDEX(index_buffer.start_addr_high),
             MAXWELL3D_REG_INDEX(index_buffer.start_addr_low),
             MAXWELL3D_REG_INDEX(index_buffer.limit_addr_high),
             MAXWELL3D_REG_INDEX(index_buffer.limit_addr_low),
             MAXWELL3D_REG_INDEX(index_buffer.format),
             MAXWELL3D_REG_INDEX(render_enable.mode),
             MAXWELL3D_REG_INDEX(clear_report_value),
             MAXWELL3D_REG_INDEX(report_semaphore.address_high),
             MAXWELL3D_REG_INDEX(report_semaphore.address_low),
             MAXWELL3D_REG_INDEX(report_semaphore.payload),
             MAXWELL3D_REG_INDEX(report_semaphore.query),
             MAXWELL3D_REG_INDEX(surface_clip),
             MAXWELL3D_REG_INDEX(surface_clip) + 1,
             MAXWELL3D_REG_INDEX(blend_color),
             MAXWELL3D_REG_INDEX(blend_color) + 1,
             MAXWELL3D_REG_INDEX(blend_color) + 2,
             MAXWELL3D_REG_INDEX(blend_color) + 3,
             MAXWELL3D_REG_INDEX(line_width_smooth),
             MAXWELL3D_REG_INDEX(line_width_aliased),
             MAXWELL3D_REG_INDEX(stencil_front_ref),
             MAXWELL3D_REG_INDEX(stencil_front_func_mask),
             MAXWELL3D_REG_INDEX(stencil_front_mask),
             MAXWELL3D_REG_INDEX(stencil_back_ref),
             MAXWELL3D_REG_INDEX(stencil_back_mask),
             MAXWELL3D_REG_INDEX(stencil_back_func_mask),
         }) {
        if (method < table.size()) {
            table[method] = always;
        }
    }
    mark(MAXWELL3D_REG_INDEX(const_color_rendering),
         sizeof(Regs::ConstantColorRendering) / sizeof(u32), always);
    {
        constexpr u32 tf_padding_begin =
            MAXWELL3D_REG_INDEX(transform_feedback) +
            sizeof(Regs::TransformFeedback::buffers) / sizeof(u32);
        constexpr u32 tf_padding_end = MAXWELL3D_REG_INDEX(transform_feedback.controls);
        mark(tf_padding_begin, tf_padding_end - tf_padding_begin, always);
    }
    {
        constexpr u32 pipeline_words = sizeof(Regs::Pipeline) / sizeof(u32);
        constexpr u32 reserved_a_word = offsetof(Regs::Pipeline, reservedA) / sizeof(u32);
        constexpr u32 register_count_word = offsetof(Regs::Pipeline, register_count) / sizeof(u32);
        constexpr u32 binding_group_word = offsetof(Regs::Pipeline, binding_group) / sizeof(u32);
        constexpr u32 reserved_word = offsetof(Regs::Pipeline, reserved) / sizeof(u32);
        for (u32 i = 0; i < Regs::MaxShaderProgram; ++i) {
            const u32 base = MAXWELL3D_REG_INDEX(pipelines) + i * pipeline_words;
            table[base + reserved_a_word] = always;
            table[base + register_count_word] = always;
            table[base + binding_group_word] = always;
            table[base + reserved_word + 2] = always;
            table[base + reserved_word + 3] = always;
        }
    }
    constexpr u32 streams = MAXWELL3D_REG_INDEX(vertex_streams);
    constexpr u32 stream_words = sizeof(Regs::VertexStream) / sizeof(u32);
    for (u32 i = 0; i < Regs::NumVertexArrays; ++i) {
        const u32 base = streams + i * stream_words;
        table[base + 1] = always;
        table[base + 2] = always;
        table[base + 0] = feature_bit(Feature::DynamicVertexInput);
        table[base + 3] = feature_bit(Feature::DynamicVertexInput);
    }
    mark(MAXWELL3D_REG_INDEX(vertex_stream_instances), Regs::NumVertexArrays,
         feature_bit(Feature::DynamicVertexInput));
    constexpr u32 transforms = MAXWELL3D_REG_INDEX(viewport_transform);
    constexpr u32 transform_words = sizeof(Regs::ViewportTransform) / sizeof(u32);
    for (u32 i = 0; i < Regs::NumViewports; ++i) {
        for (u32 word = 0; word < transform_words; ++word) {
            if (word != 6) {
                table[transforms + i * transform_words + word] = always;
            }
        }
    }
    constexpr u32 viewports = MAXWELL3D_REG_INDEX(viewports);
    constexpr u32 viewport_words = sizeof(Regs::Viewport) / sizeof(u32);
    for (u32 i = 0; i < Regs::NumViewports; ++i) {
        for (u32 word = 0; word < viewport_words; ++word) {
            if (i != 0 || (word != 2 && word != 3)) {
                table[viewports + i * viewport_words + word] = always;
            }
        }
    }
    constexpr u32 scissors = MAXWELL3D_REG_INDEX(scissor_test);
    mark(scissors, Regs::NumViewports * (sizeof(Regs::ScissorTest) / sizeof(u32)), always);
    const u32 eds1 = feature_bit(Feature::Extended);
    const u32 eds2 = feature_bit(Feature::Extended2);
    const u32 eds3_blend = feature_bit(Feature::Extended3Blend);
    const u32 dvi = feature_bit(Feature::DynamicVertexInput);
    const u32 blend_dynamic = eds3_blend | dvi;
    const u32 stencil_ops = sizeof(Regs::StencilOp) / sizeof(u32);
    mark(MAXWELL3D_REG_INDEX(vertex_attrib_format),
         sizeof(Regs::vertex_attrib_format) / (sizeof(u32)), compatible | dvi);
    mark(MAXWELL3D_REG_INDEX(blend), sizeof(Regs::blend) / sizeof(u32),
         compatible | blend_dynamic);
    mark(MAXWELL3D_REG_INDEX(blend_per_target), sizeof(Regs::blend_per_target) / (sizeof(u32)),
         compatible | blend_dynamic);
    table[MAXWELL3D_REG_INDEX(blend_per_target_enabled)] = compatible | blend_dynamic;
    const auto mark_dynamic = [&](u32 method, u32 required) {
        if (method < table.size()) {
            table[method] = required;
        }
    };
    mark_dynamic(MAXWELL3D_REG_INDEX(depth_test_enable), eds1);
    mark_dynamic(MAXWELL3D_REG_INDEX(depth_write_enabled), eds1);
    mark_dynamic(MAXWELL3D_REG_INDEX(depth_test_func), eds1);
    mark_dynamic(MAXWELL3D_REG_INDEX(depth_bounds_enable), eds1);
    mark_dynamic(MAXWELL3D_REG_INDEX(stencil_enable), eds1);
    mark_dynamic(MAXWELL3D_REG_INDEX(stencil_two_side_enable), eds1);
    mark(MAXWELL3D_REG_INDEX(stencil_front_op), stencil_ops, eds1);
    mark(MAXWELL3D_REG_INDEX(stencil_back_op), stencil_ops, eds1);
    mark_dynamic(MAXWELL3D_REG_INDEX(gl_cull_test_enabled), eds1);
    mark_dynamic(MAXWELL3D_REG_INDEX(gl_front_face), eds1);
    mark_dynamic(MAXWELL3D_REG_INDEX(gl_cull_face), eds1);
    mark_dynamic(MAXWELL3D_REG_INDEX(rasterize_enable), eds2);
    mark_dynamic(MAXWELL3D_REG_INDEX(primitive_restart.enabled), eds2);
    mark_dynamic(MAXWELL3D_REG_INDEX(polygon_offset_point_enable), eds2);
    mark_dynamic(MAXWELL3D_REG_INDEX(polygon_offset_line_enable), eds2);
    mark_dynamic(MAXWELL3D_REG_INDEX(polygon_offset_fill_enable), eds2);
    mark_dynamic(MAXWELL3D_REG_INDEX(logic_op.op), feature_bit(Feature::Extended2LogicOp));
    mark_dynamic(MAXWELL3D_REG_INDEX(logic_op.enable), feature_bit(Feature::LogicOpEnable));
    mark_dynamic(MAXWELL3D_REG_INDEX(line_stipple_enable), feature_bit(Feature::LineStippleEnable));
    mark_dynamic(MAXWELL3D_REG_INDEX(color_mask_common), blend_dynamic);
    mark(MAXWELL3D_REG_INDEX(color_mask), Regs::NumRenderTargets * sizeof(Regs::ColorMask) / sizeof(u32),
         blend_dynamic);
    mark(MAXWELL3D_REG_INDEX(iterated_blend),
         sizeof(Regs::IteratedBlend) / sizeof(u32), blend_dynamic);
    return table;
}

const std::array<u32, Maxwell3D::Regs::NUM_REGS> g_fast_draw_param_table =
    MakeFastDrawParamTable();
constexpr u32 kFastDrawCompatible = u32{1} << 31;

}

bool Maxwell3D::IsFastDrawParameter(u32 method) {
    if (method >= g_fast_draw_param_table.size()) {
        return false;
    }
    const u32 required = g_fast_draw_param_table[method];
    if (required == 0 || (required & kFastDrawCompatible) != 0) {
        return false;
    }
    const u32 active =
        1u | (VideoCommon::Nx2FastDraw::g_dynamic_state_features.load(std::memory_order_relaxed)
              << 1);
    return (required & active) == required;
}
bool Maxwell3D::IsFastDrawVertexBuffer(u32 method) {
    constexpr u32 sizes = 0x600 / sizeof(u32);
    constexpr u32 limits = MAXWELL3D_REG_INDEX(vertex_stream_limits);
    constexpr u32 limit_words = sizeof(Regs::VertexStreamLimit) / sizeof(u32);
    return (method >= sizes && method < sizes + Regs::NumVertexArrays * 2) ||
           (method >= limits && method < limits + Regs::NumVertexArrays * limit_words);
}

bool Maxwell3D::IsFastDrawCompatibleChange(u32 method, u32 previous, u32 argument) {
    namespace FastDraw = VideoCommon::Nx2FastDraw;
    if (!FastDraw::DynamicVertexInput()) {
        return false;
    }
    constexpr u32 attributes = MAXWELL3D_REG_INDEX(vertex_attrib_format);
    if (method >= attributes && method < attributes + Regs::NumVertexAttributes) {
        Regs::VertexAttribute before;
        Regs::VertexAttribute after;
        before.hex = previous;
        after.hex = argument;
        if (before.constant.Value() != after.constant.Value()) {
            return false;
        }
        static constexpr std::array<u8, 8> type_class{0, 1, 1, 2, 3, 1, 1, 1};
        return type_class[static_cast<u32>(before.type.Value())] ==
               type_class[static_cast<u32>(after.type.Value())];
    }
    if (!FastDraw::DynamicBlendState()) {
        return false;
    }
    constexpr u32 blend_base = MAXWELL3D_REG_INDEX(blend);
    constexpr u32 blend_words = sizeof(regs.blend) / sizeof(u32);
    constexpr u32 per_target_base = MAXWELL3D_REG_INDEX(blend_per_target);
    constexpr u32 per_target_words = sizeof(regs.blend_per_target) / (sizeof(u32));
    constexpr u32 per_target_stride = sizeof(regs.blend_per_target[0]) / sizeof(u32);
    const bool in_blend = method >= blend_base && method < blend_base + blend_words;
    const bool in_per_target =
        method >= per_target_base && method < per_target_base + per_target_words;
    const bool is_per_target_enabled = method == MAXWELL3D_REG_INDEX(blend_per_target_enabled);
    if (!in_blend && !in_per_target && !is_per_target_enabled) {
        return false;
    }
    using Factor = Regs::Blend::Factor;
    const auto is_dual_source = [](Factor factor) {
        switch (factor) {
        case Factor::Source1Color_D3D:
        case Factor::OneMinusSource1Color_D3D:
        case Factor::Source1Alpha_D3D:
        case Factor::OneMinusSource1Alpha_D3D:
        case Factor::Source1Color_GL:
        case Factor::OneMinusSource1Color_GL:
        case Factor::Source1Alpha_GL:
        case Factor::OneMinusSource1Alpha_GL:
            return true;
        default:
            return false;
        }
    };
    const auto uses_dual_source = [&](const auto& blend_state) {
        return is_dual_source(blend_state.color_source) ||
               is_dual_source(blend_state.color_dest) ||
               is_dual_source(blend_state.alpha_source) ||
               is_dual_source(blend_state.alpha_dest);
    };
    const auto compute = [&](const Regs::Blend& blend_state,
                             const Regs::BlendPerTarget& per_target_state, bool per_target) {
        if (!blend_state.enable[0]) {
            return false;
        }
        return per_target ? uses_dual_source(per_target_state) : uses_dual_source(blend_state);
    };
    Regs::Blend next_blend = regs.blend;
    Regs::BlendPerTarget next_per_target = regs.blend_per_target[0];
    bool next_enabled = regs.blend_per_target_enabled != 0;
    if (in_blend) {
        const u32 offset = (method - blend_base) * sizeof(u32);
        std::memcpy(reinterpret_cast<u8*>(&next_blend) + offset, &argument, sizeof(argument));
    } else if (in_per_target) {
        const u32 index = (method - per_target_base) / per_target_stride;
        if (index != 0) {
            return true;
        }
        const u32 offset = ((method - per_target_base) % per_target_stride) * sizeof(u32);
        std::memcpy(reinterpret_cast<u8*>(&next_per_target) + offset, &argument,
                    sizeof(argument));
    } else {
        next_enabled = argument != 0;
    }
    const bool before = compute(regs.blend, regs.blend_per_target[0],
                                regs.blend_per_target_enabled != 0);
    const bool after = compute(next_blend, next_per_target, next_enabled);
    return before == after;
}

bool Maxwell3D::IsFastDrawDeltaMethod(u32 method) {
    constexpr u32 cb_data = MAXWELL3D_REG_INDEX(const_buffer.buffer);
    if (method >= cb_data && method < cb_data + Regs::NumCBData) {
        return true;
    }
    switch (method) {
    case MAXWELL3D_REG_INDEX(bind_groups[0].raw_config):
    case MAXWELL3D_REG_INDEX(bind_groups[1].raw_config):
    case MAXWELL3D_REG_INDEX(bind_groups[2].raw_config):
    case MAXWELL3D_REG_INDEX(bind_groups[3].raw_config):
    case MAXWELL3D_REG_INDEX(bind_groups[4].raw_config):
        return true;
    default:
        return false;
    }
}

void Maxwell3D::ProcessMethodCall(u32 method, u32 argument, u32 nonshadow_argument, bool is_last_call) {
    if (!DrawManager::IsInstanceLoopMethod(method) && !IsFastDrawDeltaMethod(method) &&
        method != MAXWELL3D_REG_INDEX(render_enable.mode) &&
        method != MAXWELL3D_REG_INDEX(clear_report_value) &&
        method != MAXWELL3D_REG_INDEX(report_semaphore.query)) {
        VideoCommon::Nx2FastDraw::Break(VideoCommon::Nx2FastDraw::Reason::Method, method);
    }
    if (GetNativeMacroEngine().native_turing && method == MAXWELL3D_REG_INDEX(clear_surface)) {
        LOG_DEBUG(HW_GPU, "Native GPU surface clear: value={:#x}", argument);
    }
    switch (method) {
    case RootTables::SelectMethod:
        root_tables.selected = argument & 7;
        root_tables.offset = (argument >> 8) & 0xff;
        return;
    case RootTables::LoadMethod:
        if (root_tables.offset < 256 && root_tables.offset % 4 == 0) {
            root_tables.tables[root_tables.selected][root_tables.offset / 4] = argument;
            root_tables.loaded = true;
        }
        root_tables.offset += 4;
        return;
    case MAXWELL3D_REG_INDEX(wait_for_idle):
        return rasterizer->WaitForIdle();
    case MAXWELL3D_REG_INDEX(shadow_ram_control):
        shadow_state.shadow_ram_control = static_cast<Regs::ShadowRamControl>(nonshadow_argument);
        return;
    case MAXWELL3D_REG_INDEX(load_mme.instruction_ptr):
        if (front_macros) return;
        return GetNativeMacroEngine().ClearCode(regs.load_mme.instruction_ptr);
    case MAXWELL3D_REG_INDEX(load_mme.instruction):
        if (front_macros) return;
        return GetNativeMacroEngine().AddCode(regs.load_mme.instruction_ptr, argument);
    case MAXWELL3D_REG_INDEX(load_mme.start_address):
        if (front_macros) {
            ++regs.load_mme.start_address_ptr;
            return;
        }
        return ProcessMacroBind(argument);
    case MAXWELL3D_REG_INDEX(falcon[4]):
        return ProcessFirmwareCall4();
    case MAXWELL3D_REG_INDEX(const_buffer.buffer):
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 1:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 2:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 3:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 4:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 5:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 6:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 7:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 8:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 9:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 10:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 11:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 12:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 13:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 14:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 15:
        return ProcessCBData(argument);
    case MAXWELL3D_REG_INDEX(bind_groups[0].raw_config):
        return ProcessCBBind(0);
    case MAXWELL3D_REG_INDEX(bind_groups[1].raw_config):
        return ProcessCBBind(1);
    case MAXWELL3D_REG_INDEX(bind_groups[2].raw_config):
        return ProcessCBBind(2);
    case MAXWELL3D_REG_INDEX(bind_groups[3].raw_config):
        return ProcessCBBind(3);
    case MAXWELL3D_REG_INDEX(bind_groups[4].raw_config):
        return ProcessCBBind(4);
    case MAXWELL3D_REG_INDEX(report_semaphore.query):
        return ProcessQueryGet();
    case MAXWELL3D_REG_INDEX(render_enable.mode):
        return ProcessQueryCondition();
    case MAXWELL3D_REG_INDEX(clear_report_value):
        return ProcessCounterReset();
    case MAXWELL3D_REG_INDEX(sync_info):
        return ProcessSyncPoint();
    case MAXWELL3D_REG_INDEX(launch_dma):
        return upload_state.ProcessExec(regs.launch_dma.memory_layout.Value() == Regs::LaunchDMA::Layout::Pitch);
    case MAXWELL3D_REG_INDEX(inline_data):
        upload_state.ProcessData(argument, is_last_call);
        return;
    case MAXWELL3D_REG_INDEX(fragment_barrier):
        return rasterizer->FragmentBarrier();
    case MAXWELL3D_REG_INDEX(invalidate_texture_data_cache):
        rasterizer->InvalidateGPUCache();
        return rasterizer->WaitForIdle();
    case MAXWELL3D_REG_INDEX(tiled_cache_barrier):
        return rasterizer->TiledCacheBarrier();
    default:
        draw_manager.ProcessMethodCall(*this, method, argument);
        break;
    }
}

void Maxwell3D::CallMacroMethod(Core::System& system, u32 method, std::span<const u32> parameters) {
    executing_macro = 0;

    const u32 entry =
        ((method - MacroRegistersStart) >> 1) % static_cast<u32>(GetNativeMacroPositions().size());

    GetNativeMacroEngine().Execute(system, *this, GetNativeMacroPositions()[entry], parameters);
    draw_manager.DrawDeferred(*this);
}

void Maxwell3D::TraceFirstMethodWrite(u32 method, u32 argument) {
    static std::array<bool, Regs::NUM_REGS> seen{};
    if (method < seen.size() && !seen[method]) {
        seen[method] = true;
        LOG_INFO(HW_GPU, "3D method first write: {:#x} (byte {:#x}) = {:#x}", method, method * 4, argument);
    }
}

void Maxwell3D::CallStateMethod(Core::System&, u32 method, u32 method_argument) {
    DEBUG_ASSERT(executing_macro == 0);
    DEBUG_ASSERT(method < MacroRegistersStart && !execution_mask[method]);
    RecordWrite(method, method_argument, 1, 1);
    if (g_trace_first_method_writes) [[unlikely]] {
        TraceFirstMethodWrite(method, method_argument);
    }
    if (VideoCommon::Nx2Profile::Enabled()) [[unlikely]] {
        VideoCommon::Nx2Profile::Add(VideoCommon::Nx2Profile::Counter::MethodWrites, 1);
        if (regs.reg_array[method] == method_argument) {
            VideoCommon::Nx2Profile::Add(VideoCommon::Nx2Profile::Counter::SameValueWrites, 1);
        }
    }
    const u32 argument = ProcessShadowRam(method, method_argument);
    if (!SkipSameValueWrites() || regs.reg_array[method] != argument) {
        ProcessDirtyRegisters(method, argument);
    }
}

void Maxwell3D::CallMethod(Core::System& system, u32 method, u32 method_argument, bool is_last_call) {
    if (front_macros && !VideoCommon::GpuSplit::OnBackThread()) [[unlikely]] {
        ReleaseFront();
    }
    if (!fast_maxwell3d || executing_macro != 0 || method >= MacroRegistersStart ||
        method == MAXWELL3D_REG_INDEX(shadow_ram_control)) {
        return CallMethodSlow(system, method, method_argument, is_last_call);
    }
    if (VideoCommon::Nx2Perf::Verify()) {
        return VerifyCallMethod(system, method, method_argument, is_last_call);
    }
    CallMethodFast(method, method_argument, is_last_call);
}

namespace {

bool IsStoreOnlyExecutable(u32 method) {
    switch (method) {
    case MAXWELL3D_REG_INDEX(vertex_buffer.first):
    case MAXWELL3D_REG_INDEX(vertex_buffer.count):
    case MAXWELL3D_REG_INDEX(index_buffer.first):
    case MAXWELL3D_REG_INDEX(topology_override):
        return true;
    default:
        return false;
    }
}

}

void Maxwell3D::CallMethodBackExecutable(Core::System& system, u32 method, u32 method_argument,
                                         bool is_last_call) {
    if (executing_macro == 0 && method < MacroRegistersStart && !VideoCommon::Nx2Perf::Verify() &&
        method != MAXWELL3D_REG_INDEX(shadow_ram_control)) {
        CallMethodFast(method, method_argument, is_last_call);
        return;
    }
    CallMethod(system, method, method_argument, is_last_call);
}

void Maxwell3D::CallMethodFast(u32 method, u32 method_argument, bool is_last_call) {
    const u32 argument = ProcessShadowRam(method, method_argument);
    if (!execution_mask[method]) {
        if (!SkipSameValueWrites() || regs.reg_array[method] != argument) {
            ProcessDirtyRegisters(method, argument);
        }
        return;
    }
    ProcessDirtyRegisters(method, argument);
    constexpr u32 cb_data = MAXWELL3D_REG_INDEX(const_buffer.buffer);
    if (method - cb_data < 16) {
        return ProcessCBData(argument);
    }
    switch (method) {
    case MAXWELL3D_REG_INDEX(draw.begin):
        return draw_manager.DrawBegin(*this);
    case MAXWELL3D_REG_INDEX(draw.end):
        return draw_manager.DrawEnd(*this);
    case MAXWELL3D_REG_INDEX(vertex_buffer.first):
    case MAXWELL3D_REG_INDEX(vertex_buffer.count):
    case MAXWELL3D_REG_INDEX(index_buffer.first):
    case MAXWELL3D_REG_INDEX(topology_override):
        return;
    case MAXWELL3D_REG_INDEX(bind_groups[0].raw_config):
        return ProcessCBBind(0);
    case MAXWELL3D_REG_INDEX(bind_groups[1].raw_config):
        return ProcessCBBind(1);
    case MAXWELL3D_REG_INDEX(bind_groups[2].raw_config):
        return ProcessCBBind(2);
    case MAXWELL3D_REG_INDEX(bind_groups[3].raw_config):
        return ProcessCBBind(3);
    case MAXWELL3D_REG_INDEX(bind_groups[4].raw_config):
        return ProcessCBBind(4);
    default:
        return ProcessMethodCall(method, argument, method_argument, is_last_call);
    }
}

void Maxwell3D::VerifyCallMethod(Core::System& system, u32 method, u32 method_argument,
                                 bool is_last_call) {
    if ((execution_mask[method] && !IsStoreOnlyExecutable(method)) ||
        draw_manager.HasDeferredDraw()) {
        return CallMethodSlow(system, method, method_argument, is_last_call);
    }
    const u32 reg = regs.reg_array[method];
    const u32 shadow = shadow_state.reg_array[method];
    const DirtyState::Flags flags = dirty.flags;
    CallMethodFast(method, method_argument, is_last_call);
    const u32 fast_reg = regs.reg_array[method];
    const u32 fast_shadow = shadow_state.reg_array[method];
    const DirtyState::Flags fast_flags = dirty.flags;
    regs.reg_array[method] = reg;
    shadow_state.reg_array[method] = shadow;
    dirty.flags = flags;
    CallMethodSlow(system, method, method_argument, is_last_call);
    if (fast_reg == regs.reg_array[method] && fast_shadow == shadow_state.reg_array[method] &&
        fast_flags == dirty.flags) {
        return;
    }
    static std::atomic<u32> reports{};
    if (reports.fetch_add(1, std::memory_order_relaxed) >= 64) {
        return;
    }
    std::string flag_differences;
    const DirtyState::Flags differing = fast_flags ^ dirty.flags;
    for (size_t i = 0; i < differing.size(); ++i) {
        if (differing[i]) {
            flag_differences += fmt::format(" {}={}", i, fast_flags[i] ? 1 : 0);
        }
    }
    LOG_ERROR(HW_GPU,
              "Nx2Perf method: {:#x} = {:#x}: register {:#x} (old {:#x}), shadow {:#x} (old {:#x}), "
              "fast dirty flags differ:{}",
              method, method_argument, fast_reg, regs.reg_array[method], fast_shadow,
              shadow_state.reg_array[method], flag_differences);
}

void Maxwell3D::ReplayConstBufferWords(Core::System& system, std::span<const u64> entries) {
    DEBUG_ASSERT(entries.size() <= MaxConstBufferBatch);
    const auto method_of = [](u64 word) { return static_cast<u32>((word >> 8) & 0xffff); };
    const auto argument_of = [](u64 word) { return static_cast<u32>(word >> 32); };
    const u32 offset = regs.const_buffer.offset;
    const u64 bytes = entries.size() * sizeof(u32);
    const GPUVAddr address = regs.const_buffer.Address();
    if (!fast_maxwell3d || executing_macro != 0 || address == 0 ||
        offset > regs.const_buffer.size || bytes > regs.const_buffer.size - offset ||
        bytes > Core::DEVICE_PAGESIZE - ((address + offset) & Core::DEVICE_PAGEMASK)) {
        if (VideoCommon::Nx2FastDraw::Enabled() && address != 0) {
            NoteFastDrawConstantData(address + offset, address + offset + bytes);
        }
        for (const u64 entry : entries) {
            CallMethod(system, method_of(entry), argument_of(entry), true);
        }
        return;
    }
    std::array<u32, MaxConstBufferBatch> values;
    const bool replay = shadow_state.shadow_ram_control == Regs::ShadowRamControl::Replay;
    if (draw_manager.HasDeferredDraw()) {
        draw_manager.DrawDeferred(*this, true);
    }
    for (size_t i = 0; i < entries.size(); ++i) {
        const u64 entry = entries[i];
        values[i] = replay ? shadow_state.reg_array[method_of(entry)] : argument_of(entry);
    }
    if (VideoCommon::Nx2Perf::Verify()) {
        for (const u64 entry : entries) {
            CallMethod(system, method_of(entry), argument_of(entry), true);
        }
        std::array<u32, MaxConstBufferBatch> written;
        const bool mapped = memory_manager.IsFullyMappedRange(address + offset, bytes);
        if (mapped) {
            memory_manager.ReadBlockUnsafe(address + offset, written.data(), bytes);
        }
        if (regs.const_buffer.offset != offset + bytes ||
            (mapped && std::memcmp(written.data(), values.data(), bytes) != 0)) {
            static std::atomic<u32> reports{};
            if (reports.fetch_add(1, std::memory_order_relaxed) < 64) {
                LOG_ERROR(HW_GPU,
                          "Nx2Perf method: {} constant buffer words at {:#x}+{:#x}: offset {:#x}, "
                          "expected {:#x}, memory {}",
                          entries.size(), address, offset, regs.const_buffer.offset, offset + bytes,
                          mapped && std::memcmp(written.data(), values.data(), bytes) != 0
                              ? "differs"
                              : "matches");
            }
        }
        return;
    }
    if (!dirty.method_info_valid) [[unlikely]] {
        dirty.RebuildMethodInfo();
    }
    const auto control = shadow_state.shadow_ram_control;
    const bool tracked =
        control == Regs::ShadowRamControl::Track ||
        control == Regs::ShadowRamControl::TrackWithFilter;
    const bool replay_control = control == Regs::ShadowRamControl::Replay;
    auto flag_words = std::bit_cast<std::array<u64, 4>>(dirty.flags);
    bool pipeline_dirty = false;
    for (size_t i = 0; i < entries.size(); ++i) {
        const u64 entry = entries[i];
        const u32 method = method_of(entry);
        const u32 argument = argument_of(entry);
        if (tracked) {
            shadow_state.reg_array[method] = argument;
        }
        regs.reg_array[method] = replay_control ? shadow_state.reg_array[method] : values[i];
        const u32 pair = dirty.method_info[method];
        const u32 first = pair & 0xff;
        const u32 second = pair >> 8;
        flag_words[first >> 6] |= u64{1} << (first & 63);
        if (first != second) {
            flag_words[second >> 6] |= u64{1} << (second & 63);
        }
        pipeline_dirty |= dirty.pipeline_state_registers[method];
    }
    dirty.flags = std::bit_cast<DirtyState::Flags>(flag_words);
    if (pipeline_dirty) {
        dirty.pipeline_state_dirty = true;
    }
    if (VideoCommon::Nx2FastDraw::Enabled()) {
        NoteFastDrawConstantData(address + offset, address + offset + bytes);
    }
    memory_manager.WriteWordsCached(address + offset, values.data(), entries.size());
    regs.const_buffer.offset += static_cast<u32>(bytes);
}

void Maxwell3D::CallStateMethodBlock(u32 method, const u32* arguments, u32 count) {
    DEBUG_ASSERT(method + count <= Regs::NUM_REGS);
    const bool skip_same = SkipSameValueWrites();
    if (draw_manager.HasDeferredDraw()) [[unlikely]] {
        for (u32 i = 0; i < count; ++i) {
            const u32 value = ProcessShadowRam(method + i, arguments[i]);
            if (!skip_same || regs.reg_array[method + i] != value) {
                ProcessDirtyRegisters(method + i, value);
            }
        }
        return;
    }
    if (!dirty.method_info_valid) [[unlikely]] {
        dirty.RebuildMethodInfo();
    }
    const auto control = shadow_state.shadow_ram_control;
    const bool tracked = control == Regs::ShadowRamControl::Track ||
                         control == Regs::ShadowRamControl::TrackWithFilter;
    const u32* const values = control == Regs::ShadowRamControl::Replay
                                  ? shadow_state.reg_array.data() + method
                                  : arguments;
    auto& reg_array = regs.reg_array;
    const auto& method_info = dirty.method_info;
    auto flag_words = std::bit_cast<std::array<u64, 4>>(dirty.flags);
    u32 last_dirty = ~u32{0};
    bool pipeline_dirty = false;
    bool changed = false;
    for (u32 i = 0; i < count; ++i) {
        const u32 index = method + i;
        DEBUG_ASSERT(!execution_mask[index]);
        if (!skip_same || reg_array[index] != values[i]) {
            const u32 pair = method_info[index];
            if (pair != last_dirty) {
                const u32 first = pair & 0xff;
                const u32 second = pair >> 8;
                flag_words[first >> 6] |= u64{1} << (first & 63);
                if (first != second) {
                    flag_words[second >> 6] |= u64{1} << (second & 63);
                }
                last_dirty = pair;
            }
            pipeline_dirty |= dirty.pipeline_state_registers[index];
            changed = true;
        }
    }
    if (pipeline_dirty) {
        dirty.pipeline_state_dirty = true;
    }
    if (changed) {
        dirty.flags = std::bit_cast<DirtyState::Flags>(flag_words);
    }
    std::memcpy(reg_array.data() + method, values, size_t{count} * sizeof(u32));
    if (tracked) {
        std::memcpy(shadow_state.reg_array.data() + method, arguments, size_t{count} * sizeof(u32));
    }
}

size_t Maxwell3D::CallStateMethodRun(const u64* entry, size_t max_words, bool tagged) {
    const auto control = shadow_state.shadow_ram_control;
    const bool skip_same = SkipSameValueWrites();
    const u64 state_kind = tagged ? 5 : 2;
    size_t count = 0;
    if (control == Regs::ShadowRamControl::Track ||
        control == Regs::ShadowRamControl::TrackWithFilter) {
        do {
            const u64 word = entry[count];
            const u32 method = static_cast<u32>((word >> 8) & 0xffff);
            const u32 value = static_cast<u32>(word >> 32);
            shadow_state.reg_array[method] = value;
            if (!skip_same || regs.reg_array[method] != value) {
                ProcessDirtyRegisters(method, value);
            }
            ++count;
            if (count >= max_words) {
                break;
            }
            const u64 next = entry[count];
            const u32 next_method = static_cast<u32>((next >> 8) & 0xffff);
            if ((next & 0x2f) != state_kind ||
                (!tagged && (next_method >= Regs::NUM_REGS || execution_mask[next_method]))) {
                break;
            }
        } while (true);
    } else if (control == Regs::ShadowRamControl::Replay) {
        do {
            const u64 word = entry[count];
            const u32 method = static_cast<u32>((word >> 8) & 0xffff);
            const u32 value = shadow_state.reg_array[method];
            if (!skip_same || regs.reg_array[method] != value) {
                ProcessDirtyRegisters(method, value);
            }
            ++count;
            if (count >= max_words) {
                break;
            }
            const u64 next = entry[count];
            const u32 next_method = static_cast<u32>((next >> 8) & 0xffff);
            if ((next & 0x2f) != state_kind ||
                (!tagged && (next_method >= Regs::NUM_REGS || execution_mask[next_method]))) {
                break;
            }
        } while (true);
    } else {
        if (!dirty.method_info_valid) [[unlikely]] {
            dirty.RebuildMethodInfo();
        }
        const bool fast_draw = VideoCommon::Nx2FastDraw::Enabled();
        u32 last_pair = ~u32{0};
        bool break_needed = false;
        bool pipeline_dirty = false;
        bool changed = false;
        u32 break_method = 0;
        auto& reg_array = regs.reg_array;
        const auto& method_info = dirty.method_info;
        auto& pipeline_regs = dirty.pipeline_state_registers;
        auto flag_words = std::bit_cast<std::array<u64, 4>>(dirty.flags);
        const bool check_deferred = draw_manager.HasDeferredDraw();
        const u32 active_features =
            1u | (VideoCommon::Nx2FastDraw::g_dynamic_state_features.load(
                      std::memory_order_relaxed)
                  << 1);
        const auto& fast_table = g_fast_draw_param_table;
        do {
            const u64 word = entry[count];
            const u32 method = static_cast<u32>((word >> 8) & 0xffff);
            const u32 value = static_cast<u32>(word >> 32);
            const u32 previous = reg_array[method];
            if (!skip_same || previous != value) {
                changed = true;
                if (check_deferred && draw_manager.HasDeferredDraw() &&
                    !DrawManager::IsInstanceLoopMethod(method)) [[unlikely]] {
                    if (break_needed) {
                        VideoCommon::Nx2FastDraw::Break(
                            VideoCommon::Nx2FastDraw::Reason::Register, break_method);
                        break_needed = false;
                    }
                    draw_manager.DrawDeferred(*this, true);
                    last_pair = ~u32{0};
                }
                if (fast_draw && previous != value) [[unlikely]] {
                    const u32 required = fast_table[method];
                    const u32 required_features = required & ~kFastDrawCompatible;
                    bool allowed = required != 0 &&
                                   (required_features & active_features) == required_features;
                    if (allowed && (required & kFastDrawCompatible) != 0) {
                        allowed = IsFastDrawCompatibleChange(method, previous, value);
                    }
                    if (!allowed) {
                        break_needed = true;
                        break_method = method;
                    }
                }
                reg_array[method] = value;
                pipeline_dirty |= pipeline_regs[method];
                const u32 pair = method_info[method];
                if (pair != last_pair) {
                    const u32 first = pair & 0xff;
                    const u32 second = pair >> 8;
                    flag_words[first >> 6] |= u64{1} << (first & 63);
                    if (first != second) {
                        flag_words[second >> 6] |= u64{1} << (second & 63);
                    }
                    last_pair = pair;
                }
            }
            ++count;
            if (count >= max_words) {
                break;
            }
            const u64 next = entry[count];
            const u32 next_method = static_cast<u32>((next >> 8) & 0xffff);
            if ((next & 0x2f) != state_kind ||
                (!tagged && (next_method >= Regs::NUM_REGS || execution_mask[next_method]))) {
                break;
            }
        } while (true);
        if (pipeline_dirty) {
            dirty.pipeline_state_dirty = true;
        }
        if (changed) {
            dirty.flags = std::bit_cast<DirtyState::Flags>(flag_words);
        }
        if (break_needed) {
            VideoCommon::Nx2FastDraw::Break(VideoCommon::Nx2FastDraw::Reason::Register, break_method);
        }
        return count;
    }
    return count;
}

void Maxwell3D::CallMethodSlow(Core::System& system, u32 method, u32 method_argument, bool is_last_call) {
    if (executing_macro != 0 && method != executing_macro + 1) {
        DumpRecentWrites(method);
    }
    if (executing_macro != 0) {
        ASSERT(method == executing_macro + 1);
    }
    RecordWrite(method, method_argument, 1, is_last_call ? 1 : 2);

    if (method >= MacroRegistersStart) {
        ProcessMacro(system, method, &method_argument, 1, is_last_call);
        return;
    }
    if (g_trace_first_method_writes) [[unlikely]] {
        TraceFirstMethodWrite(method, method_argument);
    }

    ASSERT(method < Regs::NUM_REGS && "Invalid Maxwell3D register, increase the size of the Regs structure");
    if (VideoCommon::Nx2Profile::Enabled()) [[unlikely]] {
        VideoCommon::Nx2Profile::Add(VideoCommon::Nx2Profile::Counter::MethodWrites, 1);
        if (regs.reg_array[method] == method_argument) {
            VideoCommon::Nx2Profile::Add(VideoCommon::Nx2Profile::Counter::SameValueWrites, 1);
        }
    }
    if (method == MAXWELL3D_REG_INDEX(shadow_ram_control) && front_macros) [[unlikely]] {
        back_control_writes[back_control_count++ % back_control_writes.size()] = {
            method_argument, static_cast<u32>(shadow_state.shadow_ram_control), is_last_call ? 1U : 0U};
    }
    const u32 argument = ProcessShadowRam(method, method_argument);
    if (!execution_mask[method]) {
        if (!SkipSameValueWrites() || regs.reg_array[method] != argument) {
            ProcessDirtyRegisters(method, argument);
        }
        return;
    }
    ProcessDirtyRegisters(method, argument);
    ProcessMethodCall(method, argument, method_argument, is_last_call);
}

void Maxwell3D::DumpRecentWrites(u32 method) {
    static u32 dumps{};
    if (dumps++ >= 4) {
        return;
    }
    LOG_ERROR(HW_GPU, "Write to {:#x} while macro {:#x} collects parameters ({} so far); last writes:",
              method, executing_macro, macro_params.size());
    if (!record_write_history) {
        LOG_ERROR(HW_GPU, "Register write history disabled; EDEN_NX2_3D_HISTORY=1 enables it");
        return;
    }
    for (size_t i = 0; i < recent_writes.size(); ++i) {
        const auto& w = recent_writes[(recent_write_index + i) % recent_writes.size()];
        if (w.amount != 0) {
            LOG_ERROR(HW_GPU, "  method {:#x} arg {:#x} amount {} pending {}", w.method, w.argument,
                      w.amount, w.pending);
        }
    }
}

void Maxwell3D::CallMultiMethod(Core::System& system, u32 method, const u32* base_start, u32 amount, u32 methods_pending) {
    if (front_macros && !VideoCommon::GpuSplit::OnBackThread()) [[unlikely]] {
        ReleaseFront();
    }
    RecordWrite(method, amount ? base_start[0] : 0, amount, methods_pending);
    if (method >= MacroRegistersStart) {
        ProcessMacro(system, method, base_start, amount, amount == methods_pending);
        return;
    }
    if (draw_manager.HasDeferredDraw() && !DrawManager::IsInstanceLoopMethod(method)) [[unlikely]] {
        draw_manager.DrawDeferred(*this, true);
    }
    switch (method) {
    case MAXWELL3D_REG_INDEX(const_buffer.buffer):
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 1:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 2:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 3:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 4:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 5:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 6:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 7:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 8:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 9:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 10:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 11:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 12:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 13:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 14:
    case MAXWELL3D_REG_INDEX(const_buffer.buffer) + 15:
        ProcessCBMultiData(base_start, amount);
        break;
    case MAXWELL3D_REG_INDEX(inline_data): {
        ASSERT(methods_pending == amount);
        VideoCommon::Nx2FastDraw::Break(VideoCommon::Nx2FastDraw::Reason::InlineData);
        upload_state.ProcessData(base_start, amount);
        return;
    }
    case MAXWELL3D_REG_INDEX(draw_inline_index):
    case MAXWELL3D_REG_INDEX(inline_index_2x16.even):
    case MAXWELL3D_REG_INDEX(inline_index_4x8.index0):
        if (shadow_state.shadow_ram_control != Regs::ShadowRamControl::Replay) {
            ProcessInlineIndexMultiData(method, base_start, amount);
            break;
        }
        [[fallthrough]];
    default:
        for (u32 i = 0; i < amount; i++) {
            CallMethod(system, method, base_start[i], methods_pending - i <= 1);
        }
        break;
    }
}

void Maxwell3D::ProcessMacroUpload(u32 data) {
    GetNativeMacroEngine().AddCode(regs.load_mme.instruction_ptr++, data);
}

void Maxwell3D::ProcessMacroBind(u32 data) {
    const auto positions = GetNativeMacroPositions();
    const u32 index = regs.load_mme.start_address_ptr++;
    if (index < positions.size()) {
        positions[index] = data;
    }
}

void Maxwell3D::ProcessFirmwareCall4() {
    LOG_DEBUG(HW_GPU, "(STUBBED) called");

    regs.shadow_scratch[0] = 1;
}

void Maxwell3D::StampQueryResult(Core::System& system, u64 payload, bool long_query) {
    const GPUVAddr sequence_address{regs.report_semaphore.Address()};
    if (long_query) {
        memory_manager.Write<u64>(sequence_address + sizeof(u64), system.GPU().GetTicks());
        memory_manager.Write<u64>(sequence_address, payload);
    } else {
        memory_manager.Write<u32>(sequence_address, static_cast<u32>(payload));
    }
}

void Maxwell3D::ProcessQueryGet() {
    VideoCommon::QueryPropertiesFlags flags{};
    if (regs.report_semaphore.query.short_query == 0) {
        flags |= VideoCommon::QueryPropertiesFlags::HasTimeout;
    }
    const GPUVAddr sequence_address{regs.report_semaphore.Address()};
    const VideoCommon::QueryType query_type =
        static_cast<VideoCommon::QueryType>(regs.report_semaphore.query.report.Value());
    const u32 payload = regs.report_semaphore.payload;
    const u32 subreport = regs.report_semaphore.query.sub_report;
    switch (regs.report_semaphore.query.operation) {
    case Regs::ReportSemaphore::Operation::Release:
        if (regs.report_semaphore.query.short_query != 0) {
            flags |= VideoCommon::QueryPropertiesFlags::IsAFence;
        }
        rasterizer->Query(sequence_address, query_type, flags, payload, subreport);
        break;
    case Regs::ReportSemaphore::Operation::Acquire:
        UNIMPLEMENTED_MSG("Unimplemented query operation ACQUIRE");
        break;
    case Regs::ReportSemaphore::Operation::ReportOnly:
        rasterizer->Query(sequence_address, query_type, flags, payload, subreport);
        break;
    case Regs::ReportSemaphore::Operation::Trap:
        UNIMPLEMENTED_MSG("Unimplemented query operation TRAP");
        break;
    default:
        UNIMPLEMENTED_MSG("Unknown query operation");
        break;
    }
}

void Maxwell3D::ProcessQueryCondition() {
    if (rasterizer->AccelerateConditionalRendering()) {
        execute_on = true;
        return;
    }
    const GPUVAddr condition_address{regs.render_enable.Address()};
    switch (regs.render_enable_override) {
    case Regs::RenderEnable::Override::AlwaysRender:
        execute_on = true;
        break;
    case Regs::RenderEnable::Override::NeverRender:
        execute_on = false;
        break;
    case Regs::RenderEnable::Override::UseRenderEnable: {
        switch (regs.render_enable.mode) {
        case Regs::RenderEnable::Mode::True: {
            execute_on = true;
            break;
        }
        case Regs::RenderEnable::Mode::False: {
            execute_on = false;
            break;
        }
        case Regs::RenderEnable::Mode::Conditional: {
            Regs::ReportSemaphore::Compare cmp;
            memory_manager.ReadBlock(condition_address, &cmp, sizeof(cmp));
            execute_on = cmp.initial_sequence != 0U && cmp.initial_mode != 0U;
            break;
        }
        case Regs::RenderEnable::Mode::IfEqual: {
            Regs::ReportSemaphore::Compare cmp;
            memory_manager.ReadBlock(condition_address, &cmp, sizeof(cmp));
            execute_on = cmp.initial_sequence == cmp.current_sequence &&
                         cmp.initial_mode == cmp.current_mode;
            break;
        }
        case Regs::RenderEnable::Mode::IfNotEqual: {
            Regs::ReportSemaphore::Compare cmp;
            memory_manager.ReadBlock(condition_address, &cmp, sizeof(cmp));
            execute_on = cmp.initial_sequence != cmp.current_sequence ||
                         cmp.initial_mode != cmp.current_mode;
            break;
        }
        default: {
            UNIMPLEMENTED_MSG("Uninplemented Condition Mode!");
            execute_on = true;
            break;
        }
        }
        break;
    }
    }
}

void Maxwell3D::ProcessCounterReset() {
    const auto query_type = [clear_report = regs.clear_report_value]() {
        switch (clear_report) {
        case Tegra::Engines::Maxwell3D::Regs::ClearReport::ZPassPixelCount:
            return VideoCommon::QueryType::ZPassPixelCount64;
        case Tegra::Engines::Maxwell3D::Regs::ClearReport::StreamingPrimitivesSucceeded:
            return VideoCommon::QueryType::StreamingPrimitivesSucceeded;
        case Tegra::Engines::Maxwell3D::Regs::ClearReport::PrimitivesGenerated:
            return VideoCommon::QueryType::PrimitivesGenerated;
        case Tegra::Engines::Maxwell3D::Regs::ClearReport::VtgPrimitivesOut:
            return VideoCommon::QueryType::VtgPrimitivesOut;
        default:
            LOG_DEBUG(HW_GPU, "Unimplemented counter reset={}", clear_report);
            return VideoCommon::QueryType::Payload;
        }
    }();
    rasterizer->ResetCounter(query_type);
}

void Maxwell3D::ProcessSyncPoint() {
    if (GetNativeMacroEngine().native_turing) {
        LOG_DEBUG(HW_GPU, "Native 3D syncpoint increment: id={}, raw={:#x}", regs.sync_info.sync_point.Value(), regs.reg_array[MAXWELL3D_REG_INDEX(sync_info)]);
    }
    const u32 sync_point = regs.sync_info.sync_point.Value();
    [[maybe_unused]] const u32 cache_flush = regs.sync_info.clean_l2.Value();
    rasterizer->SignalSyncPoint(sync_point);
}

void Maxwell3D::ProcessCBBind(size_t stage_index) {
    const auto& bind_data = regs.bind_groups[stage_index];
    static std::array<std::array<bool, 32>, 5> seen{};
    if (!seen[stage_index][bind_data.shader_slot]) {
        seen[stage_index][bind_data.shader_slot] = true;
        LOG_INFO(HW_GPU, "Constant buffer bind: stage {} slot {} address {:#x} size {:#x}", stage_index,
                 bind_data.shader_slot.Value(), regs.const_buffer.Address(), regs.const_buffer.size);
    }
    if (bind_data.shader_slot >= Regs::MaxConstBuffers) {
        return;
    }
    auto& buffer = state.shader_stages[stage_index].const_buffers[bind_data.shader_slot];
    if (VideoCommon::Nx2FastDraw::Enabled() &&
        (buffer.enabled != (bind_data.valid.Value() != 0) ||
         buffer.address != regs.const_buffer.Address() || buffer.size != regs.const_buffer.size)) {
        VideoCommon::Nx2FastDraw::NoteBind(stage_index, bind_data.shader_slot);
    }
    buffer.enabled = bind_data.valid.Value() != 0;
    buffer.address = regs.const_buffer.Address();
    buffer.size = regs.const_buffer.size;

    const bool is_enabled = bind_data.valid.Value() != 0;
    if (!is_enabled) {
        rasterizer->DisableGraphicsUniformBuffer(stage_index, bind_data.shader_slot);
        return;
    }
    const GPUVAddr gpu_addr = regs.const_buffer.Address();
    const u32 size = regs.const_buffer.size;
    rasterizer->BindGraphicsUniformBuffer(stage_index, bind_data.shader_slot, gpu_addr, size);
}

void Maxwell3D::NoteFastDrawConstantData(GPUVAddr begin, GPUVAddr end) {
    namespace FastDraw = VideoCommon::Nx2FastDraw;
    constexpr u64 HeaderSize = 0x20;
    const GPUVAddr tic = regs.tex_header.Address();
    const u64 tic_size = (u64{regs.tex_header.limit} + 1) * HeaderSize;
    const GPUVAddr tsc = regs.tex_sampler.Address();
    const u64 tsc_size = (u64{regs.sampler_binding == Regs::SamplerBinding::ViaHeaderBinding
                                  ? regs.tex_header.limit
                                  : regs.tex_sampler.limit} +
                          1) *
                         HeaderSize;
    if ((begin < tic + tic_size && tic < end) || (begin < tsc + tsc_size && tsc < end)) {
        FastDraw::Break(FastDraw::Reason::TextureHeaders);
        return;
    }
    FastDraw::NoteConstantData(begin, end);
    fast_draw_header_spans.Update(memory_manager, tic, tic_size);
    fast_draw_sampler_spans.Update(memory_manager, tsc, tsc_size);
    constexpr u64 PageSize = 0x1000;
    for (GPUVAddr page = begin; page < end;) {
        const GPUVAddr page_end = (std::min)(end, (page & ~(PageSize - 1)) + PageSize);
        if (const std::optional<DAddr> device = memory_manager.GpuToCpuAddress(page)) {
            const DAddr device_end = *device + (page_end - page);
            if (fast_draw_header_spans.Intersects(*device, device_end) ||
                fast_draw_sampler_spans.Intersects(*device, device_end)) {
                FastDraw::Break(FastDraw::Reason::TextureHeaders);
                return;
            }
            FastDraw::NoteDeviceData(*device, device_end);
        }
        page = page_end;
    }
}

void Maxwell3D::ProcessCBMultiData(const u32* start_base, u32 amount) {
    const GPUVAddr buffer_address = regs.const_buffer.Address();
    ASSERT(buffer_address != 0);

    const size_t copy_size = amount * sizeof(u32);
    const size_t room = regs.const_buffer.offset < regs.const_buffer.size
                            ? regs.const_buffer.size - regs.const_buffer.offset
                            : 0;
    const size_t write_size = std::min(copy_size, room / sizeof(u32) * sizeof(u32));
    if (write_size != 0) {
        const GPUVAddr address{buffer_address + regs.const_buffer.offset};
        if (VideoCommon::Nx2FastDraw::Enabled()) {
            NoteFastDrawConstantData(address, address + write_size);
        }
        memory_manager.WriteBlockCached(address, start_base, write_size);
    }
    if (write_size != copy_size) {
        static std::atomic<bool> warned{};
        if (!warned.exchange(true, std::memory_order_relaxed)) {
            LOG_ERROR(HW_GPU,
                      "Dropping constant buffer words past the end: offset={:#x}, size={:#x}, "
                      "bytes={:#x}, written={:#x}",
                      regs.const_buffer.offset, regs.const_buffer.size, copy_size, write_size);
        }
    }

    regs.const_buffer.offset += static_cast<u32>(copy_size);
}

void Maxwell3D::ProcessCBData(u32 value) {
    ProcessCBMultiData(&value, 1);
}

void Maxwell3D::ProcessInlineIndexMultiData(u32 method, const u32* start_base, u32 amount) {
    if (amount == 0) {
        return;
    }
    const u32 argument = ProcessShadowRam(method, start_base[amount - 1]);
    ProcessDirtyRegisters(method, argument);
    draw_manager.SetInlineIndexBuffer(*this, method, start_base, amount);
}

Texture::TICEntry Maxwell3D::GetTICEntry(u32 tic_index) const {
    const GPUVAddr tic_address_gpu{regs.tex_header.Address() +
                                   tic_index * sizeof(Texture::TICEntry)};
    Texture::TICEntry tic_entry;
    memory_manager.ReadBlockUnsafe(tic_address_gpu, &tic_entry, sizeof(Texture::TICEntry));
    return tic_entry;
}

Texture::TSCEntry Maxwell3D::GetTSCEntry(u32 tsc_index) const {
    const GPUVAddr tsc_address_gpu{regs.tex_sampler.Address() +
                                   tsc_index * sizeof(Texture::TSCEntry)};
    Texture::TSCEntry tsc_entry;
    memory_manager.ReadBlockUnsafe(tsc_address_gpu, &tsc_entry, sizeof(Texture::TSCEntry));
    return tsc_entry;
}

u32 Maxwell3D::GetRegisterValue(u32 method) const {
    ASSERT(method < Regs::NUM_REGS && "Invalid Maxwell3D register");
    return regs.reg_array[method];
}

void Maxwell3D::SetHLEReplacementAttributeType(u32 bank, u32 offset,
                                               HLEReplacementAttributeType name) {
    const u64 key = (static_cast<u64>(bank) << 32) | offset;
    replace_table.emplace(key, name);
}

namespace {

struct FrontMacroSwitches {
    bool batch;
    bool borrow;
    bool keep_state;
    bool verify;
};
const FrontMacroSwitches &FrontMacroOptions() {
    using VideoCommon::Nx2Perf::On;
    using VideoCommon::Nx2Perf::Opt;
    static const FrontMacroSwitches switches{On(Opt::MacroBatch), On(Opt::MacroBorrow),
                                             On(Opt::MacroState), VideoCommon::Nx2Perf::Verify()};
    return switches;
}

}

struct Maxwell3D::FrontState {
    std::array<ControlWrite, 16> control_writes{};
    u32 control_count{};
    std::array<u32, Regs::NUM_REGS> regs{};
    std::array<u32, Regs::NUM_REGS> shadow{};
    Regs::ShadowRamControl control{};
    u32 executing_macro{};
    std::vector<u32> parameters;
    std::vector<u32> dma_words;
    std::bitset<Regs::NUM_REGS> unknown_regs;
    u32 unknown_count{};
    std::bitset<256> dma_macros;
    void MarkUnknown(u32 method) {
        if (!unknown_regs[method]) {
            unknown_regs[method] = true;
            ++unknown_count;
        }
    }
    void ForgetUnknown(u32 method) {
        if (unknown_regs[method]) {
            unknown_regs[method] = false;
            --unknown_count;
        }
    }
    void Learn(Maxwell3D& engine, VideoCommon::GpuSplit& split, u32 method) {
        split.Drain(VideoCommon::DrainSite::MacroDmaRead);
        regs[method] = engine.regs.reg_array[method];
        shadow[method] = engine.shadow_state.reg_array[method];
        ForgetUnknown(method);
    }
    u64 calls{};
    bool draw_pending{true};
    bool skip_same{};
    GPUVAddr indirect_record{};
    std::vector<u8> indirect_macros;
    u64 indirect_generation{~u64{0}};
    bool instance_loop{};
    bool same_first{};
    bool lean{};
    bool instance_coalesce{};
    FrontMacroSwitches options{};
    std::array<u8, Regs::NUM_REGS> method_kinds{};
    bool in_macro{};
    bool macro_draw_valid{};
    VideoCommon::GpuSplit::Effect macro_draw_effect{};
    u64 macro_draw_epoch{};
    bool class_table{};
    bool draw_begin_coalesce{};
    bool verify{};
    bool draw_key_valid{};
    bool draw_key_native{};
    bool draw_non_writer{};
    u64 draw_key_epoch{};
    u64 draw_key_version{};
    u64 draw_key_map{};
    bool draw_window_writer{};
    u64 draw_window_epoch{};
};

namespace {

bool FrontVerifyEnabled() {
    static const bool verify = std::getenv("EDEN_NX2_SPLIT_VERIFY") != nullptr;
    return verify;
}

bool FrontHandledOutsideDrawManager(u32 method) {
    constexpr u32 cb_data = MAXWELL3D_REG_INDEX(const_buffer.buffer);
    if (method >= cb_data && method < cb_data + 16) {
        return true;
    }
    switch (method) {
    case Maxwell3D::RootTables::SelectMethod:
    case Maxwell3D::RootTables::LoadMethod:
    case MAXWELL3D_REG_INDEX(wait_for_idle):
    case MAXWELL3D_REG_INDEX(shadow_ram_control):
    case MAXWELL3D_REG_INDEX(load_mme.instruction_ptr):
    case MAXWELL3D_REG_INDEX(load_mme.instruction):
    case MAXWELL3D_REG_INDEX(load_mme.start_address):
    case MAXWELL3D_REG_INDEX(falcon[4]):
    case MAXWELL3D_REG_INDEX(bind_groups[0].raw_config):
    case MAXWELL3D_REG_INDEX(bind_groups[1].raw_config):
    case MAXWELL3D_REG_INDEX(bind_groups[2].raw_config):
    case MAXWELL3D_REG_INDEX(bind_groups[3].raw_config):
    case MAXWELL3D_REG_INDEX(bind_groups[4].raw_config):
    case MAXWELL3D_REG_INDEX(report_semaphore.query):
    case MAXWELL3D_REG_INDEX(render_enable.mode):
    case MAXWELL3D_REG_INDEX(clear_report_value):
    case MAXWELL3D_REG_INDEX(sync_info):
    case MAXWELL3D_REG_INDEX(launch_dma):
    case MAXWELL3D_REG_INDEX(inline_data):
    case MAXWELL3D_REG_INDEX(fragment_barrier):
    case MAXWELL3D_REG_INDEX(invalidate_texture_data_cache):
    case MAXWELL3D_REG_INDEX(tiled_cache_barrier):
        return true;
    default:
        return false;
    }
}

VideoCommon::GpuSplit::Effect FrontMethodEffect(u32 method) {
    using Effect = VideoCommon::GpuSplit::Effect;
    constexpr u32 cb_data = MAXWELL3D_REG_INDEX(const_buffer.buffer);
    if (method >= cb_data && method < cb_data + 16) {
        return Effect::None;
    }
    switch (method) {
    case Maxwell3D::RootTables::SelectMethod:
    case Maxwell3D::RootTables::LoadMethod:
    case MAXWELL3D_REG_INDEX(shadow_ram_control):
    case MAXWELL3D_REG_INDEX(load_mme.instruction_ptr):
    case MAXWELL3D_REG_INDEX(load_mme.instruction):
    case MAXWELL3D_REG_INDEX(load_mme.start_address):
    case MAXWELL3D_REG_INDEX(falcon[4]):
    case MAXWELL3D_REG_INDEX(bind_groups[0].raw_config):
    case MAXWELL3D_REG_INDEX(bind_groups[1].raw_config):
    case MAXWELL3D_REG_INDEX(bind_groups[2].raw_config):
    case MAXWELL3D_REG_INDEX(bind_groups[3].raw_config):
    case MAXWELL3D_REG_INDEX(bind_groups[4].raw_config):
    case MAXWELL3D_REG_INDEX(report_semaphore.query):
    case MAXWELL3D_REG_INDEX(wait_for_idle):
    case MAXWELL3D_REG_INDEX(render_enable.mode):
    case MAXWELL3D_REG_INDEX(clear_report_value):
    case MAXWELL3D_REG_INDEX(sync_info):
    case MAXWELL3D_REG_INDEX(fragment_barrier):
    case MAXWELL3D_REG_INDEX(invalidate_texture_data_cache):
    case MAXWELL3D_REG_INDEX(tiled_cache_barrier):
        return Effect::None;
    default:
        return FrontHandledOutsideDrawManager(method) ? Effect::Unknown : Effect::Gpu;
    }
}

GPUVAddr ConstBufferWriteAddress(std::span<const u32> regs) {
    return ((GPUVAddr{regs[MAXWELL3D_REG_INDEX(const_buffer.address_high)]} << 32) |
            regs[MAXWELL3D_REG_INDEX(const_buffer.address_low)]) +
           regs[MAXWELL3D_REG_INDEX(const_buffer.offset)];
}

u32 ConstBufferRoomWords(std::span<const u32> regs) {
    const u32 offset = regs[MAXWELL3D_REG_INDEX(const_buffer.offset)];
    const u32 size = regs[MAXWELL3D_REG_INDEX(const_buffer.size)];
    return offset < size ? (size - offset) / sizeof(u32) : 0;
}

GPUVAddr ReportAddress(std::span<const u32> regs) {
    return (GPUVAddr{regs[MAXWELL3D_REG_INDEX(report_semaphore.address_high)]} << 32) |
           regs[MAXWELL3D_REG_INDEX(report_semaphore.address_low)];
}
constexpr u64 ReportBytes = 16;

void NoteLateReport(VideoCommon::GpuSplit& split, const MemoryManager& memory,
                    std::span<const u32> regs) {
    using Report = Maxwell3D::Regs::ReportSemaphore;
    decltype(Report::query) query{};
    query.raw = regs[MAXWELL3D_REG_INDEX(report_semaphore.query)];
    if (query.operation == Report::Operation::Release && query.short_query != 0 &&
        query.report == Report::Report::Payload) {
        return;
    }
    if (const auto device = memory.GpuToCpuAddress(ReportAddress(regs))) {
        split.NoteAsyncWrite(*device, ReportBytes);
    }
}

void NoteFrontReport(VideoCommon::GpuSplit& split, const MemoryManager& memory,
                     std::span<const u32> regs, bool single = true) {
    if (!VideoCommon::GpuSplit::AcquireKnownReleaseEnabled()) {
        split.NoteWrite(memory, ReportAddress(regs), ReportBytes, VideoCommon::GpuSplit::WriteKind::Other);
        NoteLateReport(split, memory, regs);
        return;
    }
    using Report = Maxwell3D::Regs::ReportSemaphore;
    decltype(Report::query) query{};
    query.raw = regs[MAXWELL3D_REG_INDEX(report_semaphore.query)];
    const bool payload = query.report == Report::Report::Payload &&
                         (query.operation == Report::Operation::Release ||
                          query.operation == Report::Operation::ReportOnly);
    const bool is_fence = query.operation == Report::Operation::Release && query.short_query != 0;
    split.NoteRelease(memory, ReportAddress(regs), query.short_query != 0 ? 4 : ReportBytes,
                      regs[MAXWELL3D_REG_INDEX(report_semaphore.payload)],
                      single && payload && VideoCommon::GpuSplit::PayloadReleaseSynchronous(is_fence));
}

bool FrontSkipSame() {
    static const bool skip = [] {
        const char* value = std::getenv("EDEN_NX2_SPLIT_SKIP");
        return value == nullptr || value[0] != '0';
    }();
    return skip;
}

[[nodiscard]] constexpr bool IsDrawMethod(u32 method) noexcept {
    switch (method) {
    case MAXWELL3D_REG_INDEX(draw.end):
    case MAXWELL3D_REG_INDEX(index_buffer32_first):
    case MAXWELL3D_REG_INDEX(index_buffer16_first):
    case MAXWELL3D_REG_INDEX(index_buffer8_first):
    case MAXWELL3D_REG_INDEX(index_buffer32_subsequent):
    case MAXWELL3D_REG_INDEX(index_buffer16_subsequent):
    case MAXWELL3D_REG_INDEX(index_buffer8_subsequent):
    case MAXWELL3D_REG_INDEX(vertex_array_instance_first):
    case MAXWELL3D_REG_INDEX(vertex_array_instance_subsequent):
    case MAXWELL3D_REG_INDEX(draw_texture.src_y0):
        return true;
    default:
        return false;
    }
}

constexpr u8 ClassOutsideDrawManager = 1 << 0;
constexpr u32 ClassEffectShift = 1;
constexpr u8 ClassDraw = 1 << 3;
constexpr u8 ClassCbData = 1 << 4;
constexpr u8 ClassDrawsOnly = 1 << 5;

bool FrontDrawsOnly(u32 method) noexcept;

u8 ComputeFrontClass(u32 method) {
    constexpr u32 cb_data = MAXWELL3D_REG_INDEX(const_buffer.buffer);
    return static_cast<u8>((FrontHandledOutsideDrawManager(method) ? ClassOutsideDrawManager : 0) |
                           (static_cast<u8>(FrontMethodEffect(method)) << ClassEffectShift) |
                           (IsDrawMethod(method) ? ClassDraw : 0) |
                           (FrontDrawsOnly(method) ? ClassDrawsOnly : 0) |
                           (method >= cb_data && method < cb_data + 16 ? ClassCbData : 0));
}

const std::array<u8, Maxwell3D::Regs::NUM_REGS> front_class_table = [] {
    std::array<u8, Maxwell3D::Regs::NUM_REGS> table{};
    for (u32 method = 0; method < table.size(); ++method) {
        table[method] = ComputeFrontClass(method);
    }
    return table;
}();

u8 FrontClass(u32 method, bool verify) {
    const u8 cls = front_class_table[method];
    if (verify) [[unlikely]] {
        const u8 old = ComputeFrontClass(method);
        if (old != cls) {
            static std::atomic<u32> reports{};
            if (reports.fetch_add(1, std::memory_order_relaxed) < 64) {
                LOG_ERROR(HW_GPU, "Nx2Perf front: class table method {:#x} has {:#x}, functions {:#x}",
                          method, cls, old);
            }
            return old;
        }
    }
    return cls;
}

VideoCommon::GpuSplit::Effect ClassEffect(u8 cls) {
    return static_cast<VideoCommon::GpuSplit::Effect>((cls >> ClassEffectShift) & 3);
}

[[nodiscard]] constexpr bool IsDrawProgramRegister(u32 method) noexcept {
    constexpr u32 pipelines = MAXWELL3D_REG_INDEX(pipelines);
    constexpr u32 pipelines_end =
        pipelines + static_cast<u32>(sizeof(Maxwell3D::Regs::pipelines) / sizeof(u32));
    constexpr u32 program_region = MAXWELL3D_REG_INDEX(program_region);
    return (method >= pipelines && method < pipelines_end) || method == program_region ||
           method == program_region + 1 || method == MAXWELL3D_REG_INDEX(rasterize_enable) ||
           method == MAXWELL3D_REG_INDEX(transform_feedback_enabled) ||
           method == Maxwell3D::Regs::MeshControl;
}

[[nodiscard]] bool FrontDrawsOnly(u32 method) noexcept {
    return !FrontHandledOutsideDrawManager(method) &&
           method != MAXWELL3D_REG_INDEX(clear_surface) &&
           method != MAXWELL3D_REG_INDEX(draw_texture.src_y0);
}

template <typename DrawEffect>
VideoCommon::GpuSplit::Effect FrontExecEffect(VideoCommon::GpuSplit::Effect effect, u32 method,
                                              u8 cls, bool class_table, bool lean,
                                              DrawEffect &&draw_effect) {
    using Effect = VideoCommon::GpuSplit::Effect;
    using VideoCommon::SplitWriteTracker;
    effect = SplitWriteTracker::Combine(effect,
                                        class_table ? ClassEffect(cls) : FrontMethodEffect(method));
    Effect method_effect = lean ? ClassEffect(cls) : FrontMethodEffect(method);
    if (method_effect == Effect::Gpu &&
        (lean ? (cls & ClassDrawsOnly) != 0 : FrontDrawsOnly(method))) {
        method_effect = draw_effect();
    }
    return SplitWriteTracker::Combine(effect, method_effect);
}

}

bool Maxwell3D::Nx2DrawProgramsOf(const Regs& regs, bool native, u64 memory_id, u64 map_serial,
                                  Tegra::Nx2DrawPrograms& out) {
    if (regs.rasterize_enable == 0 || regs.transform_feedback_enabled != 0 ||
        (native && regs.IsMeshEnabled())) {
        return false;
    }
    out = {};
    out.memory_id = memory_id;
    out.map_serial = map_serial;
    out.native = native;
    const GPUVAddr base_addr = regs.program_region.Address();
    for (size_t index = 0; index < Regs::MaxShaderProgram; ++index) {
        if (!regs.IsShaderConfigEnabled(index)) {
            continue;
        }
        const auto& config = regs.pipelines[index];
        const GPUVAddr address =
            native ? (static_cast<u64>(config.reserved[0] & 0xff) << 32) | config.reserved[1]
                   : base_addr + config.offset;
        out.addresses[index] = address | (u64{1} << 63);
    }
    return true;
}

NX2_FRONT_INLINE VideoCommon::SplitWriteTracker::Effect
Maxwell3D::FrontDrawEffect(VideoCommon::GpuSplit &split, FrontState &fs) {
    if (!fs.in_macro) {
        return ComputeFrontDrawEffect(split, fs);
    }
    if (!fs.macro_draw_valid) {
        fs.macro_draw_effect = ComputeFrontDrawEffect(split, fs);
        fs.macro_draw_epoch = fs.draw_window_epoch;
        fs.macro_draw_valid = true;
    } else if (fs.macro_draw_effect == VideoCommon::GpuSplit::Effect::Draw) {
        split.DrawEpoch(fs.macro_draw_epoch);
    }
    return fs.macro_draw_effect;
}

VideoCommon::SplitWriteTracker::Effect
Maxwell3D::ComputeFrontDrawEffect(VideoCommon::GpuSplit &split, FrontState &fs) {
    using Effect = VideoCommon::SplitWriteTracker::Effect;
    if (!VideoCommon::Nx2Perf::On(VideoCommon::Nx2Perf::Opt::MacroReadWriterSet) ||
        fs.draw_window_writer) {
        return Effect::Gpu;
    }
    const u64 epoch = Tegra::g_nx2_code_epoch.load(std::memory_order_acquire);
    const u64 version = Tegra::Nx2NonWriters().version.load(std::memory_order_acquire);
    const u64 map = memory_manager.GetMapSerial();
    const bool native = GetNativeMacroEngine().native_turing;
    if (!fs.draw_key_valid || fs.draw_key_epoch != epoch || fs.draw_key_version != version ||
        fs.draw_key_map != map || fs.draw_key_native != native) {
        fs.draw_key_valid = true;
        fs.draw_key_epoch = epoch;
        fs.draw_key_version = version;
        fs.draw_key_map = map;
        fs.draw_key_native = native;
        Tegra::Nx2DrawPrograms programs;
        fs.draw_non_writer =
            Nx2DrawProgramsOf(reinterpret_cast<const Regs&>(fs.regs), native,
                              memory_manager.GetID(), map, programs) &&
            Tegra::Nx2IsNonWriterDraw(programs, epoch);
    }
    if (!fs.draw_non_writer || (fs.draw_window_epoch != 0 && fs.draw_window_epoch != epoch)) {
        fs.draw_window_writer = true;
        return Effect::Gpu;
    }
    fs.draw_window_epoch = epoch;
    split.DrawEpoch(epoch);
    return Effect::Draw;
}

bool Maxwell3D::FrontIsWriterDraw(const Regs& regs) {
    if (regs.rasterize_enable == 0) {
        return true;
    }
    if (regs.transform_feedback_enabled != 0) {
        return true;
    }
    if (!Tegra::g_nx2_has_graphics_writer_shaders.load(std::memory_order_acquire)) {
        return false;
    }
    for (std::size_t stage = 0; stage < Regs::MaxShaderProgram; ++stage) {
        if (!regs.IsShaderConfigEnabled(stage)) {
            continue;
        }
        const u32 addr_low = regs.pipelines[stage].reserved[1];
        if (Tegra::Nx2IsGraphicsWriterShader(addr_low)) {
            return true;
        }
    }
    return false;
}

Maxwell3D::FrontState& Maxwell3D::Front(Core::System& system, VideoCommon::GpuSplit& split) {
    if (!front) [[unlikely]] {
        split.Drain(VideoCommon::DrainSite::FrontStart);
        ConsumeSink(system);
        front = std::make_unique<FrontState>();
        std::memcpy(front->regs.data(), regs.reg_array.data(), sizeof(front->regs));
        std::memcpy(front->shadow.data(), shadow_state.reg_array.data(), sizeof(front->shadow));
        front->control = shadow_state.shadow_ram_control;
        front->lean = VideoCommon::FrontLeanEnabled();
        static constexpr bool instance_coalesce = true;
        front->instance_coalesce = instance_coalesce;
        if (front->lean) {
            front->options = FrontMacroOptions();
            for (u32 method = 0; method < Regs::NUM_REGS; ++method) {
                front->method_kinds[method] = static_cast<u8>(split.FrontMethodKind(this, method));
            }
        }
        front->skip_same = SkipSameValueWrites() && FrontSkipSame();
        front->same_first = VideoCommon::Nx2Perf::On(VideoCommon::Nx2Perf::Opt::FrontSameFirst);
        front->class_table =
            front->lean || VideoCommon::Nx2Perf::On(VideoCommon::Nx2Perf::Opt::FrontClassTable);
        front->draw_begin_coalesce =
            VideoCommon::Nx2Perf::On(VideoCommon::Nx2Perf::Opt::DrawBeginCoalesce);
        front->verify = VideoCommon::Nx2Perf::Verify();
        front->executing_macro = executing_macro;
        front->parameters = std::move(macro_params);
        macro_params.clear();
        executing_macro = 0;
        front_macros = true;
    }
    return *front;
}

bool Maxwell3D::SaveStateShadow(Regs& out) const {
    if (executing_macro != 0 || !macro_params.empty()) {
        return false;
    }
    out = shadow_state;
    if (front) {
        if (front->executing_macro != 0 || !front->parameters.empty() || front->in_macro) {
            return false;
        }
        if (front->unknown_count == 0) {
            std::memcpy(out.reg_array.data(), front->shadow.data(), sizeof(front->shadow));
        } else {
            for (size_t i = 0; i < Regs::NUM_REGS; ++i) {
                if (!front->unknown_regs[i]) {
                    out.reg_array[i] = front->shadow[i];
                }
            }
        }
        out.shadow_ram_control = front->control;
    }
    return true;
}

void Maxwell3D::ReleaseFront() {
    executing_macro = front->executing_macro;
    macro_params = std::move(front->parameters);
    std::memcpy(shadow_state.reg_array.data(), front->shadow.data(), sizeof(front->shadow));
    shadow_state.shadow_ram_control = front->control;
    front.reset();
    front_macros = false;
    LOG_INFO(HW_GPU, "GPU thread split stopped: 3D macros back on the engine");
}

void Maxwell3D::FrontWrite(VideoCommon::GpuSplit& split, FrontState& fs, u32 method,
                           u32 argument, bool is_last_call, bool from_macro) {
    static_assert(MAXWELL3D_REG_INDEX(draw.begin) == 0x586);
    static_assert(MAXWELL3D_REG_INDEX(index_buffer.count) == 0x5f8);
    namespace Profile = VideoCommon::Nx2Profile;
    const bool profile = Profile::Enabled();
    if (profile) [[unlikely]] {
        constexpr u32 cb_first = MAXWELL3D_REG_INDEX(const_buffer.buffer);
        if (method >= cb_first && method < cb_first + 16) {
            Profile::Add(Profile::Counter::CbWords, 1);
        }
    }
    if (fs.unknown_count != 0 && fs.unknown_regs[method]) [[unlikely]] {
        if (fs.control == Regs::ShadowRamControl::Track ||
            fs.control == Regs::ShadowRamControl::TrackWithFilter) {
            fs.ForgetUnknown(method);
        } else {
            fs.Learn(*this, split, method);
        }
    }
    const bool executable = execution_mask[method];
    bool same_first = false;
    if (fs.same_first) {
        const bool tracked = fs.control == Regs::ShadowRamControl::Track ||
                             fs.control == Regs::ShadowRamControl::TrackWithFilter;
        same_first = !executable && fs.skip_same &&
                     fs.control != Regs::ShadowRamControl::Replay &&
                     fs.regs[method] == argument && (!tracked || fs.shadow[method] == argument);
        if (same_first && !fs.verify) {
            if (profile) [[unlikely]] {
                Profile::Add(Profile::Counter::MethodWrites, 1);
                Profile::Add(from_macro ? Profile::Counter::MacroWrites
                                        : Profile::Counter::DirectWrites, 1);
                Profile::Add(Profile::Counter::SameValueWrites, 1);
                Profile::Add(Profile::Counter::DroppedSameFirst, 1);
            }
            return;
        }
    }
    u32 value = argument;
    bool shadow_kept = true;
    if (fs.control == Regs::ShadowRamControl::Track ||
        fs.control == Regs::ShadowRamControl::TrackWithFilter) {
        shadow_kept = fs.shadow[method] == argument;
        fs.shadow[method] = argument;
    } else if (fs.control == Regs::ShadowRamControl::Replay) {
        value = fs.shadow[method];
    }
    if (fs.same_first && fs.verify) [[unlikely]] {
        const bool old_skip = !execution_mask[method] && fs.regs[method] == value &&
                              shadow_kept && fs.skip_same;
        if (old_skip != same_first) {
            static std::atomic<u32> reports{};
            if (reports.fetch_add(1, std::memory_order_relaxed) < 64) {
                LOG_ERROR(HW_GPU, "Nx2Perf front: same-first method {:#x} argument {:#x} skip {}, "
                          "old {} (control {}, regs {:#x})", method, argument, same_first, old_skip,
                          static_cast<u32>(fs.control), fs.regs[method]);
            }
        }
    }
    if (profile) [[unlikely]] {
        Profile::Add(Profile::Counter::MethodWrites, 1);
        Profile::Add(from_macro ? Profile::Counter::MacroWrites : Profile::Counter::DirectWrites, 1);
    }
    using Effect = VideoCommon::GpuSplit::Effect;
    Effect effect = fs.draw_pending ? FrontDrawEffect(split, fs) : Effect::None;
    if (executable && FrontSkipsLoopWrite(fs, method, value, shadow_kept)) {
        if (profile) [[unlikely]] {
            Profile::Add(Profile::Counter::SameValueWrites, 1);
        }
        return;
    }
    if (!executable) {
        if (fs.regs[method] == value && shadow_kept && fs.skip_same) {
            if (profile) [[unlikely]] {
                Profile::Add(Profile::Counter::SameValueWrites, 1);
            }
            return;
        }
        fs.regs[method] = value;
        if (IsDrawProgramRegister(method)) {
            fs.draw_key_valid = false;
            fs.macro_draw_valid = false;
        }
        if (from_macro) {
            split.MacroWrite(this, method, argument, effect,
                             fs.method_kinds[method]);
        } else {
            split.Method(this, method, argument, is_last_call, nullptr, effect,
                         fs.method_kinds[method]);
        }
        return;
    }
    if (method == MAXWELL3D_REG_INDEX(shadow_ram_control) && FrontVerifyEnabled()) [[unlikely]] {
        fs.control_writes[fs.control_count++ % fs.control_writes.size()] = {
            argument, static_cast<u32>(fs.control), from_macro ? 2U : 1U};
    }
    std::optional<GPUVAddr> cb_write;
    u32 cb_room{};
    if (profile && fs.regs[method] == value) [[unlikely]] {
        Profile::AddSameExecutable(method);
    }
    fs.regs[method] = value;
    const u8 cls = FrontClass(method, fs.verify);
    if (IsDrawProgramRegister(method)) {
        fs.draw_key_valid = false;
        fs.macro_draw_valid = false;
    }
    effect = FrontExecEffect(effect, method, cls, true, true,
                             [&] { return FrontDrawEffect(split, fs); });
    switch (method) {
    case MAXWELL3D_REG_INDEX(shadow_ram_control):
        fs.control = static_cast<Regs::ShadowRamControl>(argument);
        fs.shadow[method] = argument;
        break;
    case MAXWELL3D_REG_INDEX(load_mme.instruction_ptr):
        GetNativeMacroEngine().ClearCode(fs.regs[MAXWELL3D_REG_INDEX(load_mme.instruction_ptr)]);
        break;
    case MAXWELL3D_REG_INDEX(load_mme.instruction):
        GetNativeMacroEngine().AddCode(fs.regs[MAXWELL3D_REG_INDEX(load_mme.instruction_ptr)], value);
        break;
    case MAXWELL3D_REG_INDEX(load_mme.start_address): {
        const auto positions = GetNativeMacroPositions();
        u32& pointer = fs.regs[MAXWELL3D_REG_INDEX(load_mme.start_address_ptr)];
        if (pointer < positions.size()) {
            positions[pointer] = value;
        }
        ++pointer;
        break;
    }
    case MAXWELL3D_REG_INDEX(falcon[4]):
        fs.regs[MAXWELL3D_REG_INDEX(shadow_scratch)] = 1;
        break;
    default:
        if ((cls & ClassCbData) != 0) {
            cb_write = ConstBufferWriteAddress(fs.regs);
            cb_room = ConstBufferRoomWords(fs.regs);
            fs.regs[MAXWELL3D_REG_INDEX(const_buffer.offset)] += sizeof(u32);
        } else if ((cls & ClassOutsideDrawManager) == 0) {
            fs.draw_pending = true;
        }
        break;
    }
    if (fs.instance_coalesce && !fs.verify && shadow_kept &&
        method == MAXWELL3D_REG_INDEX(index_buffer.count) &&
        split.RepeatInstanceCount(this, argument, is_last_call, from_macro, effect)) {
        return;
    }
    if ((fs.draw_begin_coalesce || fs.instance_coalesce) &&
        method == MAXWELL3D_REG_INDEX(draw.begin) && ((value >> 26) & 3) == 1) [[unlikely]] {
        if (split.RepeatableMethod(this, method, argument, is_last_call, from_macro, effect,
                                   fs.verify, fs.instance_coalesce) &&
            profile) [[unlikely]] {
            Profile::Add(Profile::Counter::DrawBeginCoalesced, 1);
        }
        if (!from_macro && (cls & ClassDraw) != 0 &&
            FrontIsWriterDraw(fs.regs)) {
            split.NoteWriter();
        }
    } else if (from_macro) {
        split.MacroWrite(this, method, argument, effect, fs.method_kinds[method]);
    } else {
        split.Method(this, method, argument, is_last_call, nullptr, effect,
                     fs.method_kinds[method]);
        if ((cls & ClassDraw) != 0 &&
            FrontIsWriterDraw(fs.regs)) {
            split.NoteWriter();
        }
    }
    if (cb_write) {
        split.NoteConstBufferWrite(memory_manager, *cb_write, &value, 1, (std::min)(cb_room, 1U));
    } else if (method == MAXWELL3D_REG_INDEX(report_semaphore.query)) {
        NoteFrontReport(split, memory_manager, fs.regs);
    }
}

void Maxwell3D::FrontCallMethod(Core::System& system, VideoCommon::GpuSplit& split, u32 method,
                                u32 argument, bool is_last_call) {
    auto &fs = front && front->lean ? *front : Front(system, split);
    if (method >= MacroRegistersStart) {
        if (fs.executing_macro == 0) {
            fs.executing_macro = method;
        }
        fs.parameters.push_back(argument);
        if (is_last_call) {
            FrontRunMacro(system, split, fs);
        }
        return;
    }
    if (front_run_record != nullptr) [[unlikely]] {
        front_run_record->push_back({method, argument, is_last_call ? 1U : 0U});
    }
    FrontWrite(split, fs, method, argument, is_last_call, false);
}

void Maxwell3D::FrontCallMethodRun(Core::System& system, VideoCommon::GpuSplit& split,
                                   u32 method, const u32* words, u32 count, bool incrementing,
                                   u32 methods_pending) {
    DEBUG_ASSERT(count <= methods_pending &&
                 (incrementing ? method + count : method + 1) <= MacroRegistersStart);
    auto &fs = front && front->lean ? *front : Front(system, split);
    if (incrementing && count >= 3 && fast_maxwell3d && !fs.verify &&
        VideoCommon::GpuSplit::WritePipeEnabled() && fs.unknown_count == 0) {
        for (u32 i = 0; i < count;) {
            const auto eligible = [&](u32 index) {
                return !execution_mask[method + index] && !IsDrawProgramRegister(method + index);
            };
            if (!eligible(i)) {
                FrontWrite(split, fs, method + i, words[i], methods_pending - i <= 1, false);
                ++i;
                continue;
            }
            const bool tracked = fs.control == Regs::ShadowRamControl::Track ||
                                 fs.control == Regs::ShadowRamControl::TrackWithFilter;
            const bool replay = fs.control == Regs::ShadowRamControl::Replay;
            const u32 end = (std::min)(count, i + 64);
            u32 pending = 0;
            u32 first = i;
            const auto flush = [&] {
                if (pending != 0) {
                    const auto effect = fs.draw_pending ? FrontDrawEffect(split, fs)
                                                        : VideoCommon::GpuSplit::Effect::None;
                    split.StateMethodRun(this, method + first, words + first, pending, effect);
                    pending = 0;
                }
            };
            do {
                const u32 index = method + i;
                const u32 argument = words[i];
                const bool shadow_kept = !tracked || fs.shadow[index] == argument;
                const u32 value = replay ? fs.shadow[index] : argument;
                const bool skip = fs.skip_same && shadow_kept && fs.regs[index] == value;
                if (skip) {
                    flush();
                } else {
                    if (tracked) {
                        fs.shadow[index] = argument;
                    }
                    fs.regs[index] = value;
                    if (pending == 0) {
                        first = i;
                    }
                    ++pending;
                }
                ++i;
            } while (i < end && eligible(i));
            flush();
        }
        return;
    }
    for (u32 i = 0; i < count; ++i) {
        FrontWrite(split, fs, incrementing ? method + i : method, words[i],
                   methods_pending - i <= 1, false);
    }
}

void Maxwell3D::FrontCallMultiMethod(Core::System& system, VideoCommon::GpuSplit& split,
                                     u32 method, const u32* base_start, u32 amount,
                                     u32 methods_pending, bool allow_borrow) {
    auto &fs = front && front->lean ? *front : Front(system, split);
    if (method >= MacroRegistersStart) {
        const auto &options = fs.lean ? fs.options : FrontMacroOptions();
        if (allow_borrow && options.borrow && amount != 0 && amount == methods_pending &&
            fs.executing_macro == 0 && fs.parameters.empty()) {
            fs.executing_macro = method;
            if (!options.verify) [[likely]] {
                FrontRunMacro(system, split, fs, {base_start, amount});
                return;
            }
            static std::vector<u32> copy;
            copy.assign(base_start, base_start + amount);
            FrontRunMacro(system, split, fs, {base_start, amount});
            static u64 differences{};
            if (std::memcmp(copy.data(), base_start, amount * sizeof(u32)) != 0 &&
                ++differences <= 64) {
                LOG_ERROR(HW_GPU,
                          "Nx2Perf macro: macro {:#x}'s {} borrowed parameters changed during "
                          "the call ({} calls so far)",
                          method, amount, differences);
            }
            return;
        }
        if (fs.executing_macro == 0) {
            fs.executing_macro = method;
        }
        fs.parameters.insert(fs.parameters.end(), base_start, base_start + amount);
        if (amount == methods_pending) {
            FrontRunMacro(system, split, fs);
        }
        return;
    }
    constexpr u32 cb_data = MAXWELL3D_REG_INDEX(const_buffer.buffer);
    const auto tracked = [&fs] {
        return fs.control == Regs::ShadowRamControl::Track ||
               fs.control == Regs::ShadowRamControl::TrackWithFilter;
    };
    using Effect = VideoCommon::GpuSplit::Effect;
    Effect effect = fs.draw_pending ? FrontDrawEffect(split, fs) : Effect::None;
    std::optional<GPUVAddr> cb_write;
    u32 cb_room{};
    const u8 cls = fs.class_table ? FrontClass(method, fs.verify) : u8{0};
    if (method >= cb_data && method < cb_data + 16) {
        cb_write = ConstBufferWriteAddress(fs.regs);
        cb_room = ConstBufferRoomWords(fs.regs);
        fs.regs[MAXWELL3D_REG_INDEX(const_buffer.offset)] += amount * sizeof(u32);
    } else if (method == MAXWELL3D_REG_INDEX(inline_data)) {
        effect = Effect::Unknown;
    } else if ((method == MAXWELL3D_REG_INDEX(draw_inline_index) ||
                method == MAXWELL3D_REG_INDEX(inline_index_2x16.even) ||
                method == MAXWELL3D_REG_INDEX(inline_index_4x8.index0)) &&
               fs.control != Regs::ShadowRamControl::Replay) {
        FrontTrackInstanceLoop(fs, method, 0);
        if (amount != 0) {
            const u32 last = base_start[amount - 1];
            if (tracked()) {
                fs.shadow[method] = last;
            }
            fs.regs[method] = last;
        }
        fs.draw_pending = true;
        effect = VideoCommon::SplitWriteTracker::Combine(effect, FrontDrawEffect(split, fs));
    } else {
        for (u32 i = 0; i < amount; ++i) {
            const u32 argument = base_start[i];
            u32 value = argument;
            if (method == MAXWELL3D_REG_INDEX(shadow_ram_control) && FrontVerifyEnabled()) [[unlikely]] {
                fs.control_writes[fs.control_count++ % fs.control_writes.size()] = {
                    argument, static_cast<u32>(fs.control), 3U};
            }
            if (tracked()) {
                fs.shadow[method] = argument;
            } else if (fs.control == Regs::ShadowRamControl::Replay) {
                value = fs.shadow[method];
            }
            fs.regs[method] = value;
            FrontTrackInstanceLoop(fs, method, value);
            if (IsDrawProgramRegister(method)) {
                fs.draw_key_valid = false;
                fs.macro_draw_valid = false;
            }
            if (!execution_mask[method]) {
                continue;
            }
            effect = FrontExecEffect(effect, method, cls, fs.class_table, fs.lean,
                                     [&] { return FrontDrawEffect(split, fs); });
            switch (method) {
            case MAXWELL3D_REG_INDEX(shadow_ram_control):
                fs.control = static_cast<Regs::ShadowRamControl>(argument);
                fs.shadow[method] = argument;
                break;
            case MAXWELL3D_REG_INDEX(load_mme.instruction_ptr):
                GetNativeMacroEngine().ClearCode(value);
                break;
            case MAXWELL3D_REG_INDEX(load_mme.instruction):
                GetNativeMacroEngine().AddCode(fs.regs[MAXWELL3D_REG_INDEX(load_mme.instruction_ptr)], value);
                break;
            case MAXWELL3D_REG_INDEX(load_mme.start_address): {
                const auto positions = GetNativeMacroPositions();
                u32& pointer = fs.regs[MAXWELL3D_REG_INDEX(load_mme.start_address_ptr)];
                if (pointer < positions.size()) {
                    positions[pointer] = value;
                }
                ++pointer;
                break;
            }
            case MAXWELL3D_REG_INDEX(falcon[4]):
                fs.regs[MAXWELL3D_REG_INDEX(shadow_scratch)] = 1;
                break;
            default:
                if (fs.class_table ? (cls & ClassOutsideDrawManager) == 0
                                   : !FrontHandledOutsideDrawManager(method)) {
                    fs.draw_pending = true;
                }
                break;
            }
        }
    }
    split.MultiMethod(this, method, base_start, amount, methods_pending, nullptr, effect);
    if ((fs.class_table ? (cls & ClassDraw) != 0 : IsDrawMethod(method)) &&
        FrontIsWriterDraw(fs.regs)) {
        split.NoteWriter();
    }
    if (cb_write) {
        split.NoteConstBufferWrite(memory_manager, *cb_write, base_start, amount,
                                   (std::min)(cb_room, amount));
    } else if (method == MAXWELL3D_REG_INDEX(report_semaphore.query) && amount != 0) {
        NoteFrontReport(split, memory_manager, fs.regs, amount == 1);
    }
}

void Maxwell3D::FrontRunMacro(Core::System& system, VideoCommon::GpuSplit& split,
                              FrontState& fs, std::span<const u32> borrowed) {
#ifdef ARCHITECTURE_x86_64
    namespace Profile = VideoCommon::Nx2Profile;
    fs.in_macro = fs.lean && split.MappingsSettled(split.ConsumedNow());
    fs.macro_draw_valid = false;
    SCOPE_EXIT {
        fs.in_macro = false;
        fs.macro_draw_valid = false;
    };
    const u32 method = fs.executing_macro;
    fs.executing_macro = 0;
    if (const GPUVAddr record = std::exchange(fs.indirect_record, GPUVAddr{});
        record != 0 && borrowed.empty() && fs.parameters.size() == 6) {
        FrontRunIndirectRecord(system, split, fs, record);
        return;
    }
    auto& engine = GetNativeMacroEngine();
    const auto positions = GetNativeMacroPositions();
    const u32 start = positions[((method - MacroRegistersStart) >> 1) % positions.size()];
    const auto &options = fs.lean ? fs.options : FrontMacroOptions();
    const bool profile = Profile::Enabled();
    static const u32 trace_macro = [] {
        const char* value = std::getenv("EDEN_NX2_MACRO_TRACE");
        return value != nullptr ? static_cast<u32>(std::strtoul(value, nullptr, 0)) : ~0U;
    }();
    static u32 traced_calls{};
    const bool trace = trace_macro != ~0U && ((method - MacroRegistersStart) >> 1) == trace_macro &&
                       traced_calls < 32;
    std::string trace_line;
    if (trace) [[unlikely]] {
        if (traced_calls == 0) {
            std::string code;
            for (u32 pc = start; pc < start + 96 && pc * 3 + 2 < engine.native_code.size(); ++pc) {
                code += fmt::format(" {:08x}{:08x}{:08x}", engine.native_code[pc * 3 + 2],
                                    engine.native_code[pc * 3 + 1], engine.native_code[pc * 3]);
            }
            LOG_INFO(HW_GPU, "Nx2 macro trace {:#x}: start {:#x}, code (96-bit words):{}",
                     trace_macro, start, code);
        }
        const std::span<const u32> parameters =
            borrowed.empty() ? std::span<const u32>{fs.parameters} : borrowed;
        trace_line = "params";
        for (size_t i = 0; i < parameters.size() && i < 24; ++i) {
            trace_line += fmt::format(" {:#x}", parameters[i]);
        }
        trace_line += " | writes";
    }
    u64 writes_before{};
    u64 same_before{};
    u64 ring_before{};
    u32 dma_reads{};
    if (profile) [[unlikely]] {
        writes_before = Profile::CounterValue(Profile::Counter::MethodWrites);
        same_before = Profile::CounterValue(Profile::Counter::SameValueWrites);
        ring_before = split.WritePosition();
    }
    const u32 macro_index = (method - MacroRegistersStart) >> 1;
    namespace DmaForward = VideoCommon::DmaForward;
    std::optional<DmaForward::Plan> analyzed_plan;
    const DmaForward::Plan* dma_plan = nullptr;
    bool forwarded_call = false;
    bool verify_forward = false;
    if (VideoCommon::Nx2Perf::On(VideoCommon::Nx2Perf::Opt::DmaForward) && !trace &&
        macro_index < fs.dma_macros.size() && fs.dma_macros[macro_index]) [[unlikely]] {
        Profile::Scope profile_scope{Profile::Zone::Macro};
        static u64 forwarded_calls{};
        static u64 fallen_back{};
        static std::array<std::string_view, 8> reasons_logged{};
        const std::span<const u32> parameters =
            borrowed.empty() ? std::span<const u32>{fs.parameters} : borrowed;
        const auto read_register = [&fs](u32 address, bool& unknown) -> u32 {
            if (address >= Regs::NUM_REGS) {
                unknown = false;
                return 0;
            }
            unknown = fs.unknown_count != 0 && fs.unknown_regs[address];
            return fs.regs[address];
        };
        const auto forwardable = [](u32 address) {
            return address == MAXWELL3D_REG_INDEX(render_enable.mode);
        };
        const auto analyze = [&](auto&& read) {
            return DmaForward::Analyze(std::span<const u32>{engine.native_code}, start, parameters,
                                       std::span<const u32>{native_data_ram}, MacroRegistersStart,
                                       read, forwardable);
        };
        if (fs.control == Regs::ShadowRamControl::Replay) {
            static const DmaForward::Plan replay_plan = [] {
                DmaForward::Plan plan;
                plan.reason = "shadow RAM replay";
                return plan;
            }();
            dma_plan = &replay_plan;
        } else {
            dma_plan = &analyzed_plan.emplace(analyze(read_register));
        }
        if (!dma_plan->eligible) {
            ++fallen_back;
            const auto logged = std::ranges::find(reasons_logged, dma_plan->reason);
            const auto free = std::ranges::find(reasons_logged, std::string_view{});
            if (logged == reasons_logged.end() && free != reasons_logged.end()) {
                *free = dma_plan->reason;
                LOG_INFO(HW_GPU, "Nx2Perf dma_forward: macro {:#x} not forwarded: {}", macro_index,
                         dma_plan->reason);
            }
        } else if (VideoCommon::Nx2Perf::Verify()) {
            verify_forward = true;
        } else {
            struct ForwardRead {
                static void Run(Maxwell3D* engine, GPUVAddr source, u32 dma_words, u32* words) {
                    auto& memory = engine->memory_manager;
                    const size_t bytes = size_t{dma_words} * sizeof(u32);
                    if (memory.IsMemoryDirty(source, bytes, VideoCommon::CacheType::BufferCache)) {
                        memory.FlushRegion(source, bytes, VideoCommon::CacheType::BufferCache);
                    }
                    memory.FlushQueryResults(source, bytes);
                    memory.ReadWordsUnsafe(source, words, dma_words);
                }
            };
            struct ForwardCall {
                Maxwell3D* engine;
                Core::System* system;
                DmaForward::Snapshot snapshot;
                void operator()() const {
                    std::array<u32, DmaForward::MaxDmaWords> words{};
                    ForwardRead::Run(engine, snapshot.dma_source, snapshot.dma_words,
                                     words.data());
                    const bool ok = DmaForward::Recompute(
                        snapshot, std::span<const u32>{words.data(), snapshot.dma_words},
                        MacroRegistersStart, [this](u32 forwarded_method, u32 value) {
                            engine->ConsumeSink(*system);
                            engine->CallMethod(*system, forwarded_method, value, true);
                        });
                    static u32 failures{};
                    if (!ok && failures++ < 16) {
                        LOG_ERROR(HW_GPU, "Nx2Perf dma_forward: the back's run of a forwarded "
                                          "macro call failed or made other writes");
                    }
                }
            };
            for (size_t i = 0; i < dma_plan->num_writes; ++i) {
                const DmaForward::Write& write = dma_plan->writes[i];
                if (write.forwarded) {
                    if (i == dma_plan->snapshot.first_forwarded) {
                        split.Defer(ForwardCall{this, &system, dma_plan->snapshot},
                                    VideoCommon::GpuSplit::Effect::Unknown,
                                    VideoCommon::GpuSplit::FastDrawNeutral);
                    }
                    fs.MarkUnknown(write.method);
                    continue;
                }
                FrontWrite(split, fs, write.method, write.value, true, true);
            }
            for (size_t i = 0; i < dma_plan->num_ram_writes; ++i) {
                native_data_ram[dma_plan->ram_writes[i].first] = dma_plan->ram_writes[i].second;
            }
            forwarded_call = true;
            if ((++forwarded_calls & 0xffff) == 0) {
                LOG_INFO(HW_GPU, "Nx2Perf dma_forward: {} macro calls forwarded, {} not",
                         forwarded_calls, fallen_back);
            }
        }
    }
    static constexpr bool lazy_verify_buffers = true;
    std::array<std::array<u32, 2>, DmaForward::MaxWrites> verify_writes;
    size_t verify_count{};
    std::array<u32, DmaForward::MaxDmaWords> verify_words;
    u32 verify_word_count{};
    if (!lazy_verify_buffers) {
        verify_writes = {};
        verify_words = {};
    }
    if (!forwarded_call) {
        Profile::Scope profile_scope{Profile::Zone::Macro};
        engine.native_interpreter.active_dram = &native_data_ram;
        if (!engine.native_jit) {
            engine.native_jit = std::make_shared<TuringMacroJit>();
        }
        engine.native_jit->Prepare(engine.native_code, engine.native_code_generation,
                                   options.batch);
        const size_t parameter_count = borrowed.empty() ? fs.parameters.size() : borrowed.size();
        const auto same_value = [&fs, this](u32 address, u32 value) NX2_FRONT_LAMBDA_INLINE {
            if (execution_mask[address] || !fs.skip_same) {
                return false;
            }
            if (fs.control == Regs::ShadowRamControl::Track ||
                fs.control == Regs::ShadowRamControl::TrackWithFilter) {
                return fs.shadow[address] == value && fs.regs[address] == value;
            }
            const u32 stored =
                fs.control == Regs::ShadowRamControl::Replay ? fs.shadow[address] : value;
            return fs.regs[address] == stored;
        };
        const auto front_read = [&](u32 address) {
            if (address >= Regs::NUM_REGS) {
                return 0U;
            }
            if (fs.unknown_count != 0 && fs.unknown_regs[address]) [[unlikely]] {
                fs.Learn(*this, split, address);
            }
            return fs.regs[address];
        };
        const auto front_emit = [&](u32 address, u32 value) {
            if (trace) [[unlikely]] {
                trace_line += fmt::format(" {:#x}={:#x}", address, value);
            }
            if (verify_forward && verify_count < verify_writes.size()) [[unlikely]] {
                verify_writes[verify_count++] = {address, value};
            }
            if (address >= MacroRegistersStart) {
                return false;
            }
            if (!options.batch || !same_value(address, value)) {
                FrontWrite(split, fs, address, value, true, true);
            } else if (!options.verify) [[likely]] {
                if (profile) [[unlikely]] {
                    Profile::Add(Profile::Counter::MethodWrites, 1);
                    Profile::Add(Profile::Counter::SameValueWrites, 1);
                }
            } else {
                const u64 ring = split.WritePosition();
                const u32 reg = fs.regs[address];
                const u32 shadow = fs.shadow[address];
                const auto control = fs.control;
                FrontWrite(split, fs, address, value, true, true);
                static u64 differences{};
                if ((split.WritePosition() != ring || fs.regs[address] != reg ||
                     fs.shadow[address] != shadow || fs.control != control) &&
                    ++differences <= 64) {
                    LOG_ERROR(HW_GPU,
                              "Nx2Perf macro: macro {:#x} write {:#x} = {:#x} taken as same "
                              "value: register {:#x} -> {:#x}, shadow {:#x} -> {:#x}, ring "
                              "words {} ({} so far)",
                              method, address, value, reg, fs.regs[address], shadow,
                              fs.shadow[address], split.WritePosition() - ring, differences);
                }
            }
            if (address == 0x157 || address == 0x158) {
                if (!borrowed.empty() && fs.parameters.empty()) {
                    fs.parameters.assign(borrowed.begin(), borrowed.end());
                }
                ++dma_reads;
                if (macro_index < fs.dma_macros.size()) {
                    fs.dma_macros[macro_index] = true;
                }
                const size_t parameters_before = fs.parameters.size();
                FrontDmaRead(split, fs, method, address, value);
                if (verify_forward && address == 0x158) [[unlikely]] {
                    for (size_t i = parameters_before;
                         i < fs.parameters.size() && verify_word_count < verify_words.size();
                         ++i) {
                        verify_words[verify_word_count++] = fs.parameters[i];
                    }
                }
                if (trace) [[unlikely]] {
                    trace_line += " [dma";
                    if (address == 0x158) {
                        for (size_t i = parameters_before; i < fs.parameters.size(); ++i) {
                            trace_line += fmt::format(" {:#x}", fs.parameters[i]);
                        }
                    } else {
                        const u32 ram = fs.regs[0x156];
                        for (u32 i = 0; i < value && ram + i < native_data_ram.size(); ++i) {
                            trace_line += fmt::format(" ram[{:#x}]={:#x}", ram + i,
                                                      native_data_ram[ram + i]);
                        }
                    }
                    trace_line += "]";
                }
            }
            return true;
        };
        const TuringMacroJit::Options jit_options{.batch_emits = options.batch,
                                                  .keep_state = options.keep_state};
        static constexpr bool state_batch_enabled = true;
        const bool state_batch = state_batch_enabled && options.batch && !options.verify &&
                                 !trace && !verify_forward &&
                                 (!profile || !Profile::FastPathsDisabled());
        const auto batch_emit = [&](const u32* pairs, u32 count) {
            std::array<u32, 2 * TuringMacroJit::EmitBatch> out;
            u32 pending = 0;
            auto effect = VideoCommon::GpuSplit::Effect::None;
            bool effect_known = false;
            const auto flush = [&] {
                if (fs.lean && pending == 0) {
                    return;
                }
                split.MacroStateWrites(this, out.data(), pending, effect,
                                       fs.lean && pending != 0
                                           ? fs.method_kinds[out[0]]
                                           : VideoCommon::GpuSplit::AutoMethodKind);
                pending = 0;
                effect_known = false;
            };
            const bool tracked = fs.control == Regs::ShadowRamControl::Track ||
                                 fs.control == Regs::ShadowRamControl::TrackWithFilter;
            const bool replay = fs.control == Regs::ShadowRamControl::Replay;
            for (u32 i = 0; i < count; ++i) {
                const u32 address = pairs[i * 2];
                const u32 value = pairs[i * 2 + 1];
                if (address >= MacroRegistersStart || execution_mask[address] ||
                    address == 0x157 || address == 0x158 ||
                    (fs.unknown_count != 0 && fs.unknown_regs[address]) ||
                    IsDrawProgramRegister(address) || pending == out.size() / 2) [[unlikely]] {
                    flush();
                    front_emit(address, value);
                    continue;
                }
                if (same_value(address, value)) {
                    continue;
                }
                u32 stored = value;
                if (tracked) {
                    fs.shadow[address] = value;
                } else if (replay) {
                    stored = fs.shadow[address];
                }
                if (!effect_known) {
                    effect = fs.draw_pending ? FrontDrawEffect(split, fs)
                                             : VideoCommon::GpuSplit::Effect::None;
                    effect_known = true;
                }
                fs.regs[address] = stored;
                out[pending * 2] = address;
                out[pending * 2 + 1] = value;
                ++pending;
            }
            flush();
        };
        struct BatchingEmitter {
            decltype(front_emit)& scalar;
            decltype(batch_emit)& batch;
            bool operator()(u32 address, u32 value) const {
                return scalar(address, value);
            }
            void Batch(const u32* pairs, u32 count) const {
                batch(pairs, count);
            }
        };
        struct ScalarEmitter {
            decltype(front_emit)& scalar;
            bool operator()(u32 address, u32 value) const {
                return scalar(address, value);
            }
        };
        const auto result =
            state_batch
                ? engine.native_jit->Execute(start, fs.parameters, borrowed,
                                             std::span<u32>{native_data_ram}, front_read,
                                             BatchingEmitter{front_emit, batch_emit}, jit_options)
                : engine.native_jit->Execute(start, fs.parameters, borrowed,
                                             std::span<u32>{native_data_ram}, front_read,
                                             ScalarEmitter{front_emit}, jit_options);
        if (!result.success) {
            engine.native_execution_failed = true;
            LOG_ERROR(HW_GPU, "Native MME (JIT, split front) failed: start={:#x}, consumed={}/{}, error={}",
                      start, result.consumed, parameter_count, result.error);
        }
        if (verify_forward) [[unlikely]] {
            static u64 checked{};
            static u64 differed{};
            bool same = verify_count == dma_plan->num_writes;
            for (size_t i = 0; same && i < dma_plan->snapshot.first_forwarded; ++i) {
                same = verify_writes[i] ==
                       std::array<u32, 2>{dma_plan->writes[i].method, dma_plan->writes[i].value};
            }
            size_t index = dma_plan->snapshot.first_forwarded;
            const bool ran = DmaForward::Recompute(
                dma_plan->snapshot, std::span<const u32>{verify_words.data(), verify_word_count},
                MacroRegistersStart, [&](u32 forwarded_method, u32 value) {
                    same = same && index < verify_count &&
                           verify_writes[index] == std::array<u32, 2>{forwarded_method, value};
                    ++index;
                });
            same = same && ran;
            ++checked;
            if (!same && differed++ < 64) {
                LOG_ERROR(HW_GPU, "Nx2Perf dma_forward: macro {:#x} call differs from the drained "
                                  "run ({} writes, plan {}; {} differences in {} calls)",
                          macro_index, verify_count, dma_plan->num_writes, differed, checked);
            }
            if ((checked & 0xffff) == 0) {
                LOG_INFO(HW_GPU, "Nx2Perf dma_forward: {} calls checked, {} differed", checked,
                         differed);
            }
        }
    }
    if (trace) [[unlikely]] {
        LOG_INFO(HW_GPU, "Nx2 macro trace {:#x} call {}: {}", trace_macro, traced_calls,
                 trace_line);
        ++traced_calls;
    }
    fs.parameters.clear();
    if (fs.draw_pending) {
        const auto finish_effect = FrontDrawEffect(split, fs);
        fs.draw_pending = false;
        fs.draw_window_writer = false;
        fs.draw_window_epoch = 0;
        split.Defer([this, system_ptr = &system] { FinishFrontMacro(*system_ptr); },
                    finish_effect, VideoCommon::GpuSplit::FastDrawNeutral);
        if (FrontIsWriterDraw(fs.regs)) {
            split.NoteWriter();
        }
    }
    if (profile) [[unlikely]] {
        Profile::AddMacro((method - MacroRegistersStart) >> 1,
                          Profile::CounterValue(Profile::Counter::MethodWrites) - writes_before,
                          Profile::CounterValue(Profile::Counter::SameValueWrites) - same_before,
                          split.WritePosition() - ring_before, dma_reads);
    }
    if (FrontVerifyEnabled() && (++fs.calls & 4095) == 0) [[unlikely]] {
        FrontVerify(split, fs);
    }
#else
    (void)system;
    (void)split;
    (void)borrowed;
    fs.executing_macro = 0;
    fs.parameters.clear();
#endif
}

void Maxwell3D::FrontTrackInstanceLoop(FrontState& fs, u32 method, u32 value) {
    switch (method) {
    case MAXWELL3D_REG_INDEX(draw.begin):
        if (((value >> 26) & 3) == 0) {
            fs.instance_loop = false;
        } else if (((value >> 26) & 3) == 1) {
            fs.instance_loop = true;
        }
        break;
    case MAXWELL3D_REG_INDEX(draw_inline_index):
    case MAXWELL3D_REG_INDEX(inline_index_2x16.even):
    case MAXWELL3D_REG_INDEX(inline_index_4x8.index0):
        fs.instance_loop = false;
        break;
    default:
        break;
    }
}

bool Maxwell3D::FrontSkipsLoopWrite(FrontState& fs, u32 method, u32 value, bool shadow_kept) {
    FrontTrackInstanceLoop(fs, method, value);
    switch (method) {
    case MAXWELL3D_REG_INDEX(draw.end):
    case MAXWELL3D_REG_INDEX(vertex_buffer.first):
    case MAXWELL3D_REG_INDEX(vertex_buffer.count):
        break;
    default:
        return false;
    }
    if (!fs.skip_same || !shadow_kept || fs.regs[method] != value) {
        return false;
    }
    return method != MAXWELL3D_REG_INDEX(draw.end) || fs.instance_loop;
}

void Maxwell3D::FrontDmaRead(VideoCommon::GpuSplit& split, FrontState& fs, u32 macro, u32 method,
                             u32 count) {
    fs.macro_draw_valid = false;
    const GPUVAddr source = (GPUVAddr{fs.regs[0x154] & 0x1ffffff} << 32) | fs.regs[0x155];
    const u32 ram = fs.regs[0x156];
    const u32 words = std::min<u32>(count, 0x1000);
    const size_t read_bytes = size_t{words} * sizeof(u32);
    if (VideoCommon::Nx2Perf::On(VideoCommon::Nx2Perf::Opt::MacroReadEarly) &&
        FrontDmaReadEarly(split, fs, macro, method, source, ram, words)) {
        return;
    }
    split.Drain(VideoCommon::DrainSite::MacroDmaRead);
    if (VideoCommon::Nx2Profile::Enabled()) {
        VideoCommon::Nx2Profile::Add(VideoCommon::Nx2Profile::Counter::DmaReadBytes, read_bytes);
    }
    const bool flush_buffers =
        memory_manager.IsMemoryDirty(source, read_bytes, VideoCommon::CacheType::BufferCache);
    split.Run(
        [memory = &memory_manager, source, read_bytes, flush_buffers] {
            if (flush_buffers) {
                memory->FlushRegion(source, read_bytes, VideoCommon::CacheType::BufferCache);
            }
            memory->FlushQueryResults(source, read_bytes);
        },
        VideoCommon::DrainSite::MacroDmaFlush, VideoCommon::GpuSplit::FastDrawNeutral);
    if (method == 0x158) {
        const size_t old_size = fs.parameters.size();
        fs.parameters.resize(old_size + words);
        memory_manager.ReadWordsUnsafe(source, fs.parameters.data() + old_size, words);
    } else if (ram < native_data_ram.size()) {
        const size_t copy_words = (std::min<size_t>)(words, native_data_ram.size() - ram);
        memory_manager.ReadWordsUnsafe(source, native_data_ram.data() + ram, copy_words);
    }
}

bool Maxwell3D::FrontDmaReadEarly(VideoCommon::GpuSplit& split, FrontState& fs, u32 macro,
                                  u32 method, GPUVAddr source, u32 ram, u32 words) {
    namespace Profile = VideoCommon::Nx2Profile;
    const u64 bytes = u64{words} * sizeof(u32);
    const bool sparse = source < Tegra::g_nx2_sparse_high.load(std::memory_order_relaxed) &&
                        Tegra::g_nx2_sparse_low.load(std::memory_order_relaxed) < source + bytes;
    if (words == 0 || sparse) {
        return false;
    }
    const u64 consumed = split.SettleWrites();
    const bool writer_set =
        VideoCommon::Nx2Perf::On(VideoCommon::Nx2Perf::Opt::MacroReadWriterSet);
    std::array<u64, 5> pages;
    std::array<std::pair<u64, u64>, 5> read_ranges;
    std::array<u64, 5> read_offsets;
    size_t page_count = 0;
    using WriteKind = VideoCommon::SplitWriteTracker::WriteKind;
    for (GPUVAddr page = source & ~GPUVAddr{0xfff}; page < source + bytes; page += 0x1000) {
        const std::optional<DAddr> device = memory_manager.GpuToCpuAddress(page);
        if (page_count == pages.size() || !device || Tegra::Nx2IsGpuWrittenRegion(*device) ||
            Tegra::Nx2IsGpuWritten(*device)) {
            return false;
        }
        const u64 device_page = *device & ~u64{0xfff};
        const GPUVAddr read_begin = (std::max)(page, source);
        const GPUVAddr read_end = (std::min)(page + 0x1000, source + bytes);
        read_ranges[page_count] = {device_page + (read_begin - page), read_end - read_begin};
        read_offsets[page_count] = read_begin - source;
        pages[page_count++] = device_page;
    }
    u64 target = 0;
    u64 write_target = 0;
    u64 other_write_target = 0;
    for (size_t i = 0; i < page_count; ++i) {
        const u64 begin = pages[i];
        const u64 end = pages[i] + 0x1000;
        target = (std::max)(target, writer_set ? split.Writes().WriterReadTarget(begin, end)
                                               : split.ReadTarget(begin, end));
        write_target = (std::max)(write_target, split.Writes().LastWriteTo(begin, end));
        other_write_target = (std::max)(other_write_target,
                                        split.Writes().LastWriteTo(begin, end, WriteKind::Other));
    }
    const bool cb_overlay =
        VideoCommon::Nx2Perf::On(VideoCommon::Nx2Perf::Opt::MacroReadCbOverlay);
    const u64 unlocalized_target =
        (std::max)(split.Writes().LastUnknown(), split.Writes().LastGpu());
    const bool overlay = cb_overlay && write_target > unlocalized_target &&
                         other_write_target == 0 && split.ConstBufferWordsKept(consumed);
    if (overlay) {
        target = unlocalized_target;
    }
    const auto wait_reason = target == split.Writes().LastUnknown()
                                 ? Profile::Counter::DmaReadsWaitUnknown
                             : target == write_target ? Profile::Counter::DmaReadsWaitWrite
                                                      : Profile::Counter::DmaReadsWaitGpu;
    split.WaitUntil(target, VideoCommon::DrainSite::MacroDmaWrites);
    const u64 consumed_now = split.ConsumedNow();
    const bool skipped_draws = writer_set && split.Writes().LastGpu() > consumed_now;
    if (skipped_draws) {
        const u64 epoch = Tegra::g_nx2_code_epoch.load(std::memory_order_acquire);
        if (!split.Writes().DrawsValid(consumed_now, epoch) ||
            split.Writes().AnyPendingWrite(consumed_now, split.Writes().LastGpu(),
                                           [](u64 begin, u64 end) {
                                               return Tegra::Nx2IsProvenCode(begin, end - begin);
                                           })) {
            if (Profile::Enabled()) {
                Profile::Add(overlay ? Profile::Counter::DmaReadsOverlayFallback
                                     : Profile::Counter::DmaReadsWriterSetFallback,
                             1);
            }
            return false;
        }
    }
    for (size_t i = 0; i < page_count; ++i) {
        if (Tegra::Nx2IsGpuWrittenRegion(pages[i]) || Tegra::Nx2IsGpuWritten(pages[i])) {
            return false;
        }
        const auto [range_begin, range_size] = read_ranges[i];
        if (const u64 async_position = split.HasAsyncWrite(range_begin, range_size);
            async_position != 0 && (async_position > consumed_now ||
                                    !Tegra::Nx2AsyncReportsSettled(range_begin, range_size))) {
            return false;
        }
    }
    if (Profile::Enabled()) {
        Profile::Add(Profile::Counter::DmaReadBytes, bytes);
        Profile::Add(Profile::Counter::DmaReadsEarly, 1);
        if (target > consumed) {
            Profile::Add(wait_reason, 1);
            if (wait_reason == Profile::Counter::DmaReadsWaitWrite && cb_overlay) {
                Profile::Add(other_write_target != 0 ? Profile::Counter::DmaReadsWaitWriteOther
                             : !split.ConstBufferWordsKept(consumed)
                                 ? Profile::Counter::DmaReadsWaitWriteCbLost
                                 : Profile::Counter::DmaReadsWaitWriteCbOlder,
                             1);
            }
        }
        if (skipped_draws) {
            Profile::Add(Profile::Counter::DmaReadsWriterSet, 1);
        }
        if (overlay) {
            Profile::Add(target > consumed ? Profile::Counter::DmaReadsOverlayWaited
                                           : Profile::Counter::DmaReadsOverlayNoWait,
                         1);
        }
    }
    const auto apply_overlay = [&](u32* out) {
        for (size_t i = 0; i < page_count; ++i) {
            split.OverlayConstBufferWords(consumed_now, read_ranges[i].first, read_ranges[i].second,
                                          reinterpret_cast<u8*>(out) + read_offsets[i]);
        }
    };
    if (!VideoCommon::Nx2Perf::Verify()) [[likely]] {
        if (overlay) {
            auto& words_read = fs.dma_words;
            words_read.resize(words);
            memory_manager.ReadWordsUnsafe(source, words_read.data(), words);
            apply_overlay(words_read.data());
            if (method == 0x158) {
                fs.parameters.insert(fs.parameters.end(), words_read.begin(), words_read.end());
            } else if (ram < native_data_ram.size()) {
                const size_t copy_words = (std::min<size_t>)(words, native_data_ram.size() - ram);
                std::memcpy(native_data_ram.data() + ram, words_read.data(),
                            copy_words * sizeof(u32));
            }
            return true;
        }
        if (method == 0x158) {
            const size_t old_size = fs.parameters.size();
            fs.parameters.resize(old_size + words);
            memory_manager.ReadWordsUnsafe(source, fs.parameters.data() + old_size, words);
        } else if (ram < native_data_ram.size()) {
            const size_t copy_words = (std::min<size_t>)(words, native_data_ram.size() - ram);
            memory_manager.ReadWordsUnsafe(source, native_data_ram.data() + ram, copy_words);
        }
        return true;
    }
    auto& read = fs.dma_words;
    read.resize(words);
    memory_manager.ReadWordsUnsafe(source, read.data(), words);
    if (overlay) {
        apply_overlay(read.data());
    }
    split.Drain(VideoCommon::DrainSite::MacroDmaRead);
    const bool verify_flush_buffers =
        memory_manager.IsMemoryDirty(source, bytes, VideoCommon::CacheType::BufferCache);
    split.Run(
        [memory = &memory_manager, source, bytes, verify_flush_buffers] {
            if (verify_flush_buffers) {
                memory->FlushRegion(source, bytes, VideoCommon::CacheType::BufferCache);
            }
            memory->FlushQueryResults(source, bytes);
        },
        VideoCommon::DrainSite::MacroDmaFlush, VideoCommon::GpuSplit::FastDrawNeutral);
    static u32 logged{};
    static u64 writer_set_reads{};
    static u64 writer_set_mismatches{};
    bool mismatch = false;
    for (u32 i = 0; i < words; ++i) {
        const u32 drained = memory_manager.Read<u32>(source + u64{i} * sizeof(u32));
        if (drained != read[i]) {
            mismatch = true;
            if (logged < 64) {
                ++logged;
                LOG_ERROR(HW_GPU,
                          "Nx2Perf {}: macro {:#x} DMA read of {} words at {:#x}: word {} is "
                          "{:#x} without the drain, {:#x} after it",
                          skipped_draws ? "macro_read_writer_set" : "split", macro, words, source,
                          i, read[i], drained);
            }
        }
        read[i] = drained;
    }
    if (skipped_draws) {
        writer_set_mismatches += mismatch ? 1 : 0;
        if ((++writer_set_reads & 4095) == 0 || (mismatch && writer_set_mismatches <= 64)) {
            LOG_INFO(HW_GPU,
                     "Nx2Perf macro_read_writer_set: {} early reads past queued proven draws, {} "
                     "differed from the drained read",
                     writer_set_reads, writer_set_mismatches);
        }
    }
    for (u32 i = 0; i < words; ++i) {
        if (method == 0x158) {
            fs.parameters.push_back(read[i]);
        } else if (ram + i < native_data_ram.size()) {
            native_data_ram[ram + i] = read[i];
        }
    }
    return true;
}

void Maxwell3D::FrontVerify(VideoCommon::GpuSplit& split, FrontState& fs) {
    split.Drain(VideoCommon::DrainSite::FrontVerify);
    static u64 checks{};
    static u64 differences{};
    ++checks;
    std::array<u32, Regs::NUM_REGS> expected;
    std::memcpy(expected.data(), regs.reg_array.data(), sizeof(expected));
    for (const auto& [method, value] : method_sink) {
        expected[method] = shadow_state.shadow_ram_control == Regs::ShadowRamControl::Replay
                               ? shadow_state.reg_array[method]
                               : value;
    }
    static u64 control_differences{};
    if ((fs.control != shadow_state.shadow_ram_control ||
         fs.shadow[MAXWELL3D_REG_INDEX(shadow_ram_control)] != shadow_state.reg_array[MAXWELL3D_REG_INDEX(shadow_ram_control)] ||
         fs.regs[MAXWELL3D_REG_INDEX(shadow_ram_control)] != expected[MAXWELL3D_REG_INDEX(shadow_ram_control)]) &&
        control_differences < 4) {
        LOG_WARNING(HW_GPU, "Split shadow RAM control writes, front ({} total) / back ({} total):",
                    fs.control_count, back_control_count);
        for (u32 i = 0; i < 16; ++i) {
            const auto& f = fs.control_writes[(fs.control_count + i) % 16];
            const auto& b = back_control_writes[(back_control_count + i) % 16];
            LOG_WARNING(HW_GPU, "  front {:#x} (mode {}, path {}) | back {:#x} (mode {}, last {})",
                        f.argument, f.before, f.path, b.argument, b.before, b.path);
        }
    }
    for (u32 i = 0; i < Regs::NUM_REGS; ++i) {
        if (fs.unknown_count != 0 && fs.unknown_regs[i]) {
            fs.regs[i] = expected[i];
            fs.shadow[i] = shadow_state.reg_array[i];
            fs.ForgetUnknown(i);
            continue;
        }
        if (fs.regs[i] != expected[i]) {
            if (differences++ < 64) {
                LOG_WARNING(HW_GPU, "Split front register {:#x}: front {:#x}, back {:#x}", i,
                            fs.regs[i], expected[i]);
            }
            fs.regs[i] = expected[i];
            fs.draw_key_valid = false;
            fs.macro_draw_valid = false;
            fs.draw_window_writer = true;
        }
    }
    if (fs.control != shadow_state.shadow_ram_control) {
        if (control_differences++ < 16) {
            LOG_WARNING(HW_GPU, "Split front shadow RAM control {} vs back {}",
                        static_cast<u32>(fs.control),
                        static_cast<u32>(shadow_state.shadow_ram_control));
        }
        fs.control = shadow_state.shadow_ram_control;
    }
    for (u32 i = 0; i < Regs::NUM_REGS; ++i) {
        if (fs.shadow[i] != shadow_state.reg_array[i]) {
            if (control_differences++ < 16) {
                LOG_WARNING(HW_GPU, "Split front shadow register {:#x}: front {:#x}, back {:#x}", i,
                            fs.shadow[i], shadow_state.reg_array[i]);
            }
            fs.shadow[i] = shadow_state.reg_array[i];
        }
    }
    if ((checks & 63) == 1) {
        LOG_INFO(HW_GPU, "Split front register checks: {} done, {} differences", checks, differences);
    }
}

void Maxwell3D::FrontRunIndirectRecord(Core::System& system, VideoCommon::GpuSplit& split,
                                       FrontState& fs, GPUVAddr record) {
    VideoCommon::Nx2Profile::Add(VideoCommon::Nx2Profile::Counter::IndirectRecords, 1);
    const u32 topology = fs.parameters[0];
    fs.parameters.clear();
    if (fs.draw_pending) {
        const auto finish_effect = FrontDrawEffect(split, fs);
        fs.draw_pending = false;
        fs.draw_window_writer = false;
        fs.draw_window_epoch = 0;
        split.Defer([this, system_ptr = &system] { FinishFrontMacro(*system_ptr); },
                    finish_effect, VideoCommon::GpuSplit::FastDrawNeutral);
    }
    split.Defer([this, system_ptr = &system, topology,
                 record] { BackDrawIndexedIndirect(*system_ptr, topology, record); },
                FrontDrawEffect(split, fs));
    if (FrontIsWriterDraw(fs.regs)) {
        split.NoteWriter();
    }
    constexpr std::array<std::pair<u32, u32>, 7> cleanup{{
        {0x5f7, 0}, {0x446, 0}, {0x50d, 0}, {0x50e, 0}, {0x8e3, 0x640}, {0x8e4, 0}, {0x8e5, 0},
    }};
    for (const auto& [address, value] : cleanup) {
        FrontWrite(split, fs, address, value, true, true);
    }
}

bool Maxwell3D::IsIndirectDrawMacro(FrontState& fs, u32 method) {
#ifdef ARCHITECTURE_x86_64
    auto& engine = GetNativeMacroEngine();
    const auto positions = GetNativeMacroPositions();
    if (positions.empty()) {
        return false;
    }
    const size_t index = ((method - MacroRegistersStart) >> 1) % positions.size();
    if (fs.indirect_generation != engine.native_code_generation ||
        fs.indirect_macros.size() != positions.size()) {
        fs.indirect_generation = engine.native_code_generation;
        fs.indirect_macros.assign(positions.size(), 0);
    }
    if (fs.indirect_macros[index] != 0) {
        return fs.indirect_macros[index] == 1;
    }
    constexpr u32 topology = 4, count = 0x111, instances = 1, first = 0x222, base_vertex = 0x333,
                  base_instance = 0x444;
    std::vector<u32> parameters{topology, count, instances, first, base_vertex, base_instance};
    constexpr std::array<std::pair<u32, u32>, 16> expected{{
        {0x5f7, first}, {0x446, base_vertex}, {0x50d, base_vertex}, {0x50e, base_instance},
        {0x8e3, 0x640}, {0x8e4, base_vertex}, {0x8e5, base_instance}, {0x586, topology},
        {0x5f8, count}, {0x585, 0}, {0x446, 0}, {0x50d, 0}, {0x50e, 0}, {0x8e3, 0x640},
        {0x8e4, 0}, {0x8e5, 0},
    }};
    std::vector<u32> scratch_ram(native_data_ram.begin(), native_data_ram.end());
    std::vector<std::pair<u32, u32>> writes;
    if (!engine.native_jit) {
        engine.native_jit = std::make_shared<TuringMacroJit>();
    }
    engine.native_jit->Prepare(engine.native_code, engine.native_code_generation);
    const auto result = engine.native_jit->Execute(
        positions[index], parameters, std::span<u32>{scratch_ram},
        [&fs](u32 address) { return address < Regs::NUM_REGS ? fs.regs[address] : 0U; },
        [&writes](u32 address, u32 value) {
            writes.emplace_back(address, value);
            return address < MacroRegistersStart && writes.size() < 64;
        });
    const bool match = result.success && writes.size() == expected.size() &&
                       std::equal(writes.begin(), writes.end(), expected.begin());
    fs.indirect_macros[index] = match ? 1 : 2;
    if (match) {
        LOG_INFO(HW_GPU, "Native macro {:#x} is DrawIndexedIndirect: GPU-written records are drawn "
                         "indirectly by the host GPU",
                 method);
    }
    return match;
#else
    (void)fs;
    (void)method;
    return false;
#endif
}

bool Maxwell3D::FrontTakeIndirectRecord(u32 parameter_method, GPUVAddr record) {
    static const bool enabled = [] {
        const char* value = std::getenv("EDEN_NX2_INDIRECT_RECORDS");
        return value == nullptr || value[0] != '0';
    }();
    if (!enabled || !front_macros || front == nullptr) {
        return false;
    }
    FrontState& fs = *front;
    if (fs.executing_macro == 0 || parameter_method != fs.executing_macro + 1 ||
        fs.parameters.size() != 1) {
        return false;
    }
    const u32 topology = fs.parameters[0];
    if (!(topology <= 6 || (topology >= 0xA && topology <= 0xD))) {
        return false;
    }
    if (!IsIndirectDrawMacro(fs, fs.executing_macro)) {
        return false;
    }
    fs.indirect_record = record;
    return true;
}

void Maxwell3D::BackDrawIndexedIndirect(Core::System& system, u32 topology, GPUVAddr record) {
    ConsumeSink(system);
    const u32 estimate = static_cast<u32>(EstimateIndexBufferSize());
    regs.vertex_id_base = 0;
    regs.global_base_vertex_index = 0;
    regs.global_base_instance_index = 0;
    dirty.flags[VideoCommon::Dirty::IndexBuffer] = true;
    static const bool replace_enabled = [] {
        const char* value = std::getenv("EDEN_NX2_INDIRECT_REPLACE");
        return value == nullptr || value[0] != '0';
    }();
    std::optional<u32> driver_bank;
    if (replace_enabled) {
        const GPUVAddr driver_cb = regs.const_buffer.Address();
        const auto& vertex_buffers = state.shader_stages[0].const_buffers;
        for (u32 bank = 0; bank < vertex_buffers.size(); ++bank) {
            if (vertex_buffers[bank].enabled && vertex_buffers[bank].address == driver_cb) {
                driver_bank = bank;
                break;
            }
        }
        static std::atomic<u32> logged_banks{};
        const u32 bit = driver_bank ? 1U << *driver_bank : 1U << 31;
        if ((logged_banks.fetch_or(bit, std::memory_order_relaxed) & bit) == 0) {
            if (driver_bank) {
                LOG_INFO(HW_GPU, "Indirect records: driver constants at {:#x} are vertex c[{}]",
                         driver_cb, *driver_bank);
            } else {
                LOG_WARNING(HW_GPU, "Indirect records: no vertex constant buffer binds the driver "
                                    "constants at {:#x}: base vertex and instance read zero",
                            driver_cb);
            }
        }
    }
    const bool replace = driver_bank.has_value();
    if (replace) {
        engine_state = EngineHint::OnHLEMacro;
        SetHLEReplacementAttributeType(*driver_bank, 0x640, HLEReplacementAttributeType::BaseVertex);
        SetHLEReplacementAttributeType(*driver_bank, 0x644,
                                       HLEReplacementAttributeType::BaseInstance);
    }
    auto& params = draw_manager.indirect_state;
    params.is_byte_count = false;
    params.is_indexed = true;
    params.include_count = false;
    params.count_start_address = 0;
    params.indirect_start_address = record;
    params.buffer_size = 5 * sizeof(u32);
    params.max_draw_counts = 1;
    params.stride = 0;
    params.from_record = true;
    draw_manager.DrawIndexedIndirect(*this, static_cast<Regs::PrimitiveTopology>(topology), 0,
                                     estimate);
    params.from_record = false;
    if (replace) {
        engine_state = EngineHint::None;
        replace_table.clear();
    }
}

void Maxwell3D::FinishFrontMacro(Core::System& system) {
    ConsumeSink(system);
    draw_manager.DrawDeferred(*this);
}

}
