// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <vector>

#include "audio_core/common/common.h"
#include "audio_core/renderer/effect/effect_info_base.h"
#include "common/common_types.h"
#include "common/fixed_point.h"

namespace AudioCore::Renderer {

class DelayInfo : public EffectInfoBase {
public:
    struct ParameterVersion1 {
         std::array<s8, MaxChannels> inputs;
         std::array<s8, MaxChannels> outputs;
         u16 channel_count_max;
         u16 channel_count;
         u32 delay_time_max;
         u32 delay_time;
         Common::FixedPoint<18, 14> sample_rate;
         Common::FixedPoint<18, 14> in_gain;
         Common::FixedPoint<18, 14> feedback_gain;
         Common::FixedPoint<18, 14> wet_gain;
         Common::FixedPoint<18, 14> dry_gain;
         Common::FixedPoint<18, 14> channel_spread;
         Common::FixedPoint<18, 14> lowpass_amount;
         ParameterState state;
    };
    static_assert(sizeof(ParameterVersion1) <= sizeof(EffectInfoBase::InParameterVersion1),
                  "DelayInfo::ParameterVersion1 has the wrong size!");

    struct ParameterVersion2 {
         std::array<s8, MaxChannels> inputs;
         std::array<s8, MaxChannels> outputs;
         s16 channel_count_max;
         s16 channel_count;
         s32 delay_time_max;
         s32 delay_time;
         s32 sample_rate;
         s32 in_gain;
         s32 feedback_gain;
         s32 wet_gain;
         s32 dry_gain;
         s32 channel_spread;
         s32 lowpass_amount;
         ParameterState state;
    };
    static_assert(sizeof(ParameterVersion2) <= sizeof(EffectInfoBase::InParameterVersion2),
                  "DelayInfo::ParameterVersion2 has the wrong size!");

    struct DelayLine {
        Common::FixedPoint<50, 14> Read() const {
            return buffer[buffer_pos];
        }

        void Write(const Common::FixedPoint<50, 14> value) {
            buffer[buffer_pos] = value;
            buffer_pos = static_cast<u32>((buffer_pos + 1) % buffer.size());
        }

        s32 sample_count_max{};
        s32 sample_count{};
        std::vector<Common::FixedPoint<50, 14>> buffer{};
        u32 buffer_pos{};
        Common::FixedPoint<18, 14> decay_rate{};
    };

    struct State {
         std::array<s32, 8> unk_000;
         std::array<DelayLine, MaxChannels> delay_lines;
         Common::FixedPoint<18, 14> feedback_gain;
         Common::FixedPoint<18, 14> delay_feedback_gain;
         Common::FixedPoint<18, 14> delay_feedback_cross_gain;
         Common::FixedPoint<18, 14> lowpass_gain;
         Common::FixedPoint<18, 14> lowpass_feedback_gain;
         std::array<Common::FixedPoint<50, 14>, MaxChannels> lowpass_z;
    };
    static_assert(sizeof(State) <= sizeof(EffectInfoBase::State),
                  "DelayInfo::State has the wrong size!");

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
