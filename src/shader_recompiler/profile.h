// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/common_types.h"

namespace Shader {

enum class Stage : u32;

struct Profile {
    u32 supported_spirv{0x00010000};
    bool unified_descriptor_binding{};
    bool runtime_rectangle_sampling{};
    bool support_descriptor_aliasing{};
    bool support_int8{};
    bool support_uniform_and_storage_buffer_8bit{};
    bool support_storage_buffer_8bit{};
    bool support_int16{};
    bool support_uniform_and_storage_buffer_16bit{};
    bool support_storage_buffer_16bit{};
    bool support_int64{};
    bool support_vertex_instance_id{};
    bool support_float_controls{};
    bool support_separate_denorm_behavior{};
    bool support_separate_rounding_mode{};
    bool support_fp16_denorm_preserve{};
    bool support_fp32_denorm_preserve{};
    bool support_fp16_denorm_flush{};
    bool support_fp32_denorm_flush{};
    bool support_fp16_signed_zero_nan_preserve{};
    bool support_fp32_signed_zero_nan_preserve{};
    bool support_fp64_signed_zero_nan_preserve{};
    bool support_explicit_workgroup_layout{};
    bool support_workgroup_layout_8bit_access{};
    bool support_workgroup_layout_16bit_access{};
    bool support_shader_quad_control{};
    bool support_quad_shuffles{};
    bool support_vote{};
    bool support_shuffle_relative{};
    u32 supported_subgroup_stages{0x7F};
    bool support_viewport_index_layer_non_geometry{};
    bool support_viewport_mask{};
    bool support_typeless_image_loads{};
    bool support_demote_to_helper_invocation{};
    bool support_int64_atomics{};
    bool support_shared_int64_atomics{};
    bool support_derivative_control{};
    bool support_geometry_shader_passthrough{};
    bool support_native_ndc{};
    bool support_gl_nv_gpu_shader_5{};
    bool support_gl_amd_gpu_shader_half_float{};
    bool support_gl_texture_shadow_lod{};
    bool support_gl_warp_intrinsics{};
    bool support_gl_variable_aoffi{};
    bool support_gl_sparse_textures{};
    bool support_gl_derivative_control{};
    bool support_scaled_attributes{};
    bool support_multi_viewport{};
    bool support_geometry_streams{};
    bool support_spirv_variable_image_offsets{};
    bool support_sampled_image_array_nonuniform_indexing{};
    bool support_storage_image_array_nonuniform_indexing{};
    bool support_uniform_texel_buffer_array_nonuniform_indexing{};
    bool support_storage_texel_buffer_array_nonuniform_indexing{};

    bool warp_size_potentially_larger_than_guest{};

    bool lower_left_origin_mode{};
    bool need_declared_frag_colors{};
    bool need_fastmath_off{};
    bool need_gather_subpixel_offset{};

    bool has_broken_spirv_clamp{};
    bool has_broken_spirv_position_input{};
    bool has_broken_unsigned_image_offsets{};
    bool has_broken_signed_operations{};
    bool has_broken_fp16_float_controls{};
    bool has_broken_fp32_denorm_flush{};
    bool has_broken_mesh_global_memory_calls{};
    bool mesh_global_load_output_parameters{};
    bool has_gl_component_indexing_bug{};
    bool has_gl_precise_bug{};
    bool has_gl_cbuf_ftou_bug{};
    bool has_gl_bool_ref_bug{};
    bool ignore_nan_fp_comparisons{};
    bool has_broken_spirv_subgroup_mask_vector_extract_dynamic{};
    bool has_broken_spirv_subgroup_shuffle{};
    bool support_cooperative_hmma{};
    bool has_broken_spirv_fragment_shuffle{};
    u32 max_subgroup_size{};

    u32 gl_max_compute_smem_size{};

    bool has_broken_robust{};

    u64 min_ssbo_alignment{};
    u32 max_user_clip_distances{};

    bool support_raw_global_memory{};
    static constexpr u32 RAW_GLOBAL_TABLE_OFFSET{0xF00};
    static constexpr u32 RAW_GLOBAL_TABLE_ADDRESS_OFFSET{0xF08};
    static constexpr u32 RAW_GLOBAL_TABLE_ENTRY_SIZE{24};
    static constexpr u32 RAW_GLOBAL_TABLE_SSBO_ENTRIES_WORD{4};
    static constexpr u32 RAW_GLOBAL_ALIAS_COUNT_OFFSET{0xF18};
    static constexpr u32 RAW_GLOBAL_ALIAS_ADDRESS_OFFSET{0xF20};
    static constexpr u32 RAW_GLOBAL_ALIAS_LOW_OFFSET{0xF28};
    static constexpr u32 RAW_GLOBAL_ALIAS_HIGH_OFFSET{0xF30};

    bool SupportsSubgroupStage(Stage stage) const {
        return (supported_subgroup_stages & (1u << static_cast<u32>(stage))) != 0;
    }
};

}
