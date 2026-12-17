// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <span>

#include "audio_core/common/common.h"
#include "common/common_types.h"

namespace AudioCore::Renderer {
class EdgeMatrix;
class SplitterContext;
class EffectContext;
class BehaviorInfo;

class MixInfo {
public:
    struct InParameter {
         f32 volume;
         u32 sample_rate;
         u32 buffer_count;
         bool in_use;
         bool is_dirty;
         s32 mix_id;
         u32 effect_count;
         s32 node_id;
         char unk01C[0x8];
         std::array<std::array<f32, MaxMixBuffers>, MaxMixBuffers> mix_volumes;
         s32 dest_mix_id;
         s32 dest_splitter_id;
         char unk92C[0x4];
    };
    static_assert(sizeof(InParameter) == 0x930, "MixInfo::InParameter has the wrong size!");

    struct InDirtyParameter {
         u32 magic;
         s32 count;
         char unk08[0x18];
    };
    static_assert(sizeof(InDirtyParameter) == 0x20,
                  "MixInfo::InDirtyParameter has the wrong size!");

    MixInfo(std::span<s32> effect_order_buffer, s32 effect_count, BehaviorInfo& behavior);

    void Cleanup();

    void ClearEffectProcessingOrder();

    bool Update(EdgeMatrix& edge_matrix, const InParameter& in_params,
                EffectContext& effect_context, SplitterContext& splitter_context,
                const BehaviorInfo& behavior);

    bool UpdateConnection(EdgeMatrix& edge_matrix, const InParameter& in_params,
                          SplitterContext& splitter_context);

    bool HasAnyConnection() const;

    f32 volume{};
    u32 sample_rate{};
    s16 buffer_count{};
    bool in_use{};
    bool enabled{};
    s32 mix_id{UnusedMixId};
    s32 node_id{};
    s16 buffer_offset{};
    s32 distance_from_final_mix{InvalidDistanceFromFinalMix};
    std::span<s32> effect_order_buffer;
    const s32 effect_count;
    s32 dst_mix_id{UnusedMixId};
    std::array<std::array<f32, MaxMixBuffers>, MaxMixBuffers> mix_volumes{};
    s32 dst_splitter_id{UnusedSplitterId};
    const bool long_size_pre_delay_supported;
};

}
