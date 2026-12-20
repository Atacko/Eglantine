// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstddef>
#include <vector>

#include "audio_core/common/common.h"
#include "audio_core/renderer/effect/effect_info_base.h"
#include "common/common_types.h"
#include "common/fixed_point.h"

namespace AudioCore::Renderer {

class LightLimiterInfo : public EffectInfoBase {
public:
    enum class ProcessingMode : u8 {
        Mode0,
        Mode1,
    };

    struct ParameterVersion1 {
         std::array<s8, MaxChannels> inputs;
         std::array<s8, MaxChannels> outputs;
         u16 channel_count_max;
         u16 channel_count;
         u32 sample_rate;
         s32 look_ahead_time_max;
         s32 attack_time;
         s32 release_time;
         s32 look_ahead_time;
         f32 attack_coeff;
         f32 release_coeff;
         f32 threshold;
         f32 input_gain;
         f32 output_gain;
         s32 look_ahead_samples_min;
         s32 look_ahead_samples_max;
         ParameterState state;
         bool statistics_enabled;
         bool statistics_reset_required;
         ProcessingMode processing_mode;
    };
    static_assert(offsetof(ParameterVersion1, processing_mode) == 0x43);
    static_assert(sizeof(ParameterVersion1) <= sizeof(EffectInfoBase::InParameterVersion1),
                  "LightLimiterInfo::ParameterVersion1 has the wrong size!");

    struct ParameterVersion2 {
         std::array<s8, MaxChannels> inputs;
         std::array<s8, MaxChannels> outputs;
         u16 channel_count_max;
         u16 channel_count;
         u32 sample_rate;
         s32 look_ahead_time_max;
         s32 attack_time;
         s32 release_time;
         s32 look_ahead_time;
         f32 attack_coeff;
         f32 release_coeff;
         f32 threshold;
         f32 input_gain;
         f32 output_gain;
         s32 look_ahead_samples_min;
         s32 look_ahead_samples_max;
         ParameterState state;
         bool statistics_enabled;
         bool statistics_reset_required;
         ProcessingMode processing_mode;
    };
    static_assert(offsetof(ParameterVersion2, processing_mode) == 0x43);
    static_assert(sizeof(ParameterVersion2) <= sizeof(EffectInfoBase::InParameterVersion2),
                  "LightLimiterInfo::ParameterVersion2 has the wrong size!");

    struct State {
        std::array<Common::FixedPoint<49, 15>, MaxChannels> samples_average;
        std::array<Common::FixedPoint<49, 15>, MaxChannels> compression_gain;
        std::array<s32, MaxChannels> look_ahead_sample_offsets;
        std::array<std::vector<Common::FixedPoint<49, 15>>, MaxChannels> look_ahead_sample_buffers;
    };
    static_assert(sizeof(State) <= sizeof(EffectInfoBase::State),
                  "LightLimiterInfo::State has the wrong size!");

    struct StatisticsInternal {
         std::array<f32, MaxChannels> channel_max_sample;
         std::array<f32, MaxChannels> channel_compression_gain_min;
    };
    static_assert(sizeof(StatisticsInternal) == 0x30,
                  "LightLimiterInfo::StatisticsInternal has the wrong size!");

    void Update(BehaviorInfo::ErrorInfo& error_info, const InParameterVersion1& in_params,
                const PoolMapper& pool_mapper) override;

    void Update(BehaviorInfo::ErrorInfo& error_info, const InParameterVersion2& in_params,
                const PoolMapper& pool_mapper) override;

    void UpdateForCommandGeneration() override;

    void InitializeResultState(EffectResultState& result_state) override;

    void UpdateResultState(EffectResultState& cpu_state, EffectResultState& dsp_state) override;

    CpuAddr GetWorkbuffer(s32 index) override;
};

}
