// SPDX-FileCopyrightText: Copyright (c) 2026 seedds (nxnative)
// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT


#pragma once

#include <span>
#include <string>
#include <vector>

#include "common/common_types.h"
#include "shader_recompiler/shader_info.h"
#include "video_core/nvn/shader/nvn_driver_layout.h"
#include "video_core/nvn/shader/nvn_program_map.h"

namespace VideoCommon::Nvn {

enum class DescriptorKind : u8 {
    CombinedImageSampler = 1,
    StorageImage = 3,
    UniformTexelBuffer = 4,
    StorageTexelBuffer = 5,
    UniformBuffer = 6,
    StorageBuffer = 7,
};

enum class DescriptorRole : u8 {
    DriverTable,
    ProgramConstants,
    HandleTable,
    UniformBuffer,
    StorageBuffer,
    Texture,
    Image,
    TexelBuffer,
};

struct HandleRef {
    HandleSource source{HandleSource::None};
    u32 slot{};
    u32 bank{};
    u32 byte_offset{};
    u32 element_stride{HandleStride};
    bool per_element{true};

    auto operator<=>(const HandleRef&) const = default;
};

[[nodiscard]] constexpr HandleRef HandleElement(HandleRef ref, u32 index) noexcept {
    if (!ref.per_element) {
        return ref;
    }
    ref.byte_offset += index * ref.element_stride;
    if (ref.source != HandleSource::UniformBuffer && ref.source != HandleSource::Program) {
        ref.slot += index;
    }
    return ref;
}

enum class StorageSource : u8 {
    None,
    DriverTable,
    ComputeUniformEntry,
    ComputeStorageEntry,
    UniformBufferWord,
};

struct DescriptorBinding {
    u32 binding{};
    DescriptorKind kind{DescriptorKind::UniformBuffer};
    DescriptorRole role{DescriptorRole::UniformBuffer};
    u32 count{1};
    u32 slot{};
    StorageSource storage_source{StorageSource::None};
    u32 storage_bank{};
    u32 storage_offset{};
    u32 storage_index{};
    ShaderStage stage{};
    u32 stage_mask{};
    HandleRef texture;
    HandleRef sampler;
    std::vector<u32> handle_program;
    Shader::TextureType type{Shader::TextureType::Color2D};
    Shader::ImageFormat image_format{Shader::ImageFormat::Typeless};
    bool is_depth{};
    bool is_multisample{};
    bool is_integer{};
    bool is_written{};
    bool is_atomic_target{};
    bool is_raw_global_table{};
    bool is_read{};
    bool supported{true};
    std::string issue;
};

struct StageInfo {
    ShaderStage stage{};
    const Shader::Info& info;
    const ComputeDriverLayout* compute{};
};

struct LayoutOptions {
    bool descriptor_aliasing{};
    u32 first_binding{};
};

struct DescriptorLayout {
    std::vector<DescriptorBinding> bindings;
    u32 binding_count{};
    bool uses_rescaling_uniform{};
    bool uses_render_area{};
    bool uses_raw_global_memory{};
    bool stores_raw_global_memory{};
    bool raw_stores_written_through{};
    bool requires_guest_warp{};
    bool uses_cooperative_matrix{};
    bool uses_bindless_table{};
    u32 bindless_types_mask{};
    u32 unsupported_count{};

    [[nodiscard]] bool UsesPushConstants() const noexcept {
        return uses_rescaling_uniform || uses_render_area;
    }
    [[nodiscard]] bool AllSupported() const noexcept {
        return unsupported_count == 0;
    }
};

[[nodiscard]] inline bool RawStoresWrittenThrough(const Shader::Info& info) noexcept {
    return info.stores_raw_global_memory && info.raw_global_store_alias;
}

[[nodiscard]] DescriptorLayout BuildDescriptorLayout(std::span<const StageInfo> stages,
                                                     const LayoutOptions& options = {});

[[nodiscard]] std::string DescribeLayout(const DescriptorLayout& layout);

}
