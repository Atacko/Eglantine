// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>

#include "audio_core/common/common.h"
#include "audio_core/renderer/effect/effect_info_base.h"
#include "common/common_types.h"
#include "common/fixed_point.h"

namespace AudioCore::Renderer {

class CompressorInfo : public EffectInfoBase {
public:
    struct ParameterVersion1 {
         std::array<s8, MaxChannels> inputs;
         std::array<s8, MaxChannels> outputs;
         s16 channel_count_max;
         s16 channel_count;
         s32 sample_rate;
         f32 threshold;
         f32 compressor_ratio;
         s32 attack_time;
         s32 release_time;
         f32 unk_24;
         f32 unk_28;
         f32 unk_2C;
         f32 out_gain;
         ParameterState state;
         bool makeup_gain_enabled;
    };
    static_assert(sizeof(ParameterVersion1) <= sizeof(EffectInfoBase::InParameterVersion1),
                  "CompressorInfo::ParameterVersion1 has the wrong size!");

    struct ParameterVersion2 {
         std::array<s8, MaxChannels> inputs;
         std::array<s8, MaxChannels> outputs;
         s16 channel_count_max;
         s16 channel_count;
         s32 sample_rate;
         f32 threshold;
         f32 compressor_ratio;
         s32 attack_time;
         s32 release_time;
         f32 unk_24;
         f32 unk_28;
         f32 unk_2C;
         f32 out_gain;
         ParameterState state;
         bool makeup_gain_enabled;
    };
    static_assert(sizeof(ParameterVersion2) <= sizeof(EffectInfoBase::InParameterVersion2),
                  "CompressorInfo::ParameterVersion2 has the wrong size!");

    struct State {
        f32 unk_00;
        f32 unk_04;
        f32 unk_08;
        f32 unk_0C;
        f32 unk_10;
        f32 unk_14;
        f32 unk_18;
        f32 makeup_gain;
        f32 unk_20;
        char unk_24[0x1C];
    };
    static_assert(sizeof(State) <= sizeof(EffectInfoBase::State),
                  "CompressorInfo::State has the wrong size!");

    void Update(BehaviorInfo::ErrorInfo& error_info, const InParameterVersion1& in_params,
                const PoolMapper& pool_mapper) override;

    void Update(BehaviorInfo::ErrorInfo& error_info, const InParameterVersion2& in_params,
                const PoolMapper& pool_mapper) override;

    void UpdateForCommandGeneration() override;

    CpuAddr GetWorkbuffer(s32 index) override;
};

}
