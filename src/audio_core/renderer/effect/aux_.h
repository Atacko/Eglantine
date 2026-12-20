// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>

#include "audio_core/common/common.h"
#include "audio_core/renderer/effect/effect_info_base.h"
#include "common/common_types.h"

namespace AudioCore::Renderer {
class AuxInfo : public EffectInfoBase {
public:
    struct ParameterVersion1 {
         std::array<s8, MaxMixBuffers> inputs;
         std::array<s8, MaxMixBuffers> outputs;
         u32 mix_buffer_count;
         u32 sample_rate;
         u32 count_max;
         u32 mix_buffer_count_max;
         CpuAddr send_buffer_info_address;
         CpuAddr send_buffer_address;
         CpuAddr return_buffer_info_address;
         CpuAddr return_buffer_address;
         u32 mix_buffer_sample_size;
         u32 sample_count;
         u32 mix_buffer_sample_count;
    };
    static_assert(sizeof(ParameterVersion1) <= sizeof(EffectInfoBase::InParameterVersion1),
                  "AuxInfo::ParameterVersion1 has the wrong size!");

    struct ParameterVersion2 {
         std::array<s8, MaxMixBuffers> inputs;
         std::array<s8, MaxMixBuffers> outputs;
         u32 mix_buffer_count;
         u32 sample_rate;
         u32 count_max;
         u32 mix_buffer_count_max;
         CpuAddr send_buffer_info_address;
         CpuAddr send_buffer_address;
         CpuAddr return_buffer_info_address;
         CpuAddr return_buffer_address;
         u32 mix_buffer_sample_size;
         u32 sample_count;
         u32 mix_buffer_sample_count;
    };
    static_assert(sizeof(ParameterVersion2) <= sizeof(EffectInfoBase::InParameterVersion2),
                  "AuxInfo::ParameterVersion2 has the wrong size!");

    struct AuxInfoDsp {
         u32 read_offset;
         u32 write_offset;
         u32 lost_sample_count;
         u32 total_sample_count;
         char unk10[0x30];
    };
    static_assert(sizeof(AuxInfoDsp) == 0x40, "AuxInfo::AuxInfoDsp has the wrong size!");

    struct AuxBufferInfo {
         AuxInfoDsp cpu_info;
         AuxInfoDsp dsp_info;
    };
    static_assert(sizeof(AuxBufferInfo) == 0x80, "AuxInfo::AuxBufferInfo has the wrong size!");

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
