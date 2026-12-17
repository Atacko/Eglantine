// SPDX-FileCopyrightText: Copyright 2025 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>

#include "audio_core/common/common.h"
#include "audio_core/renderer/effect/effect_info_base.h"
#include "common/common_types.h"

namespace AudioCore::Renderer {

class BiquadFilterInfo : public EffectInfoBase {
public:
    struct ParameterVersion1 {
         std::array<s8, MaxChannels> inputs;
         std::array<s8, MaxChannels> outputs;
         std::array<s16, 3> b;
         std::array<s16, 2> a;
         s8 channel_count;
         ParameterState state;
    };
    static_assert(sizeof(ParameterVersion1) <= sizeof(EffectInfoBase::InParameterVersion1),
                  "BiquadFilterInfo::ParameterVersion1 has the wrong size!");

    struct ParameterVersion2 {
         std::array<s8, MaxChannels> inputs;
         std::array<s8, MaxChannels> outputs;
         u32 padding;
         std::array<f32, 3> b;
         std::array<f32, 2> a;
         s8 channel_count;
         ParameterState state;
         u16 reserved;
    };
    static_assert(sizeof(ParameterVersion2) <= sizeof(EffectInfoBase::InParameterVersion2),
                  "BiquadFilterInfo::ParameterVersion2 has the wrong size!");

    void Update(BehaviorInfo::ErrorInfo& error_info, const InParameterVersion1& in_params,
                const PoolMapper& pool_mapper) override;

    void Update(BehaviorInfo::ErrorInfo& error_info, const InParameterVersion2& in_params,
                const PoolMapper& pool_mapper) override;

    void UpdateForCommandGeneration() override;

    void InitializeResultState(EffectResultState& result_state) override;

    void UpdateResultState(EffectResultState& cpu_state, EffectResultState& dsp_state) override;
};

}
