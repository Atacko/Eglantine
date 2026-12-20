// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>

#include "audio_core/common/common.h"
#include "common/common_types.h"
#include "common/fixed_point.h"

namespace AudioCore::Renderer {
struct VoiceState {
    struct BiquadFilterState {
        s64 s0;
        s64 s1;
        s64 s2;
        s64 s3;
    };

    struct AdpcmContext {
        u16 header;
        s16 yn0;
        s16 yn1;
    };

    u64 played_sample_count;
    u32 offset;
    u32 wave_buffer_index;

    std::array<bool, MaxWaveBuffers> wave_buffer_valid;
    u32 wave_buffers_consumed;

    std::array<s16, MaxWaveBuffers * 2> sample_history;
    Common::FixedPoint<49, 15> fraction;
    AdpcmContext adpcm_context;

    std::array<std::array<BiquadFilterState, MaxBiquadFilters>, MaxBiquadFilters> biquad_states;
    std::array<s32, MaxMixBuffers> previous_samples;
    u32 external_context_size;
    bool external_context_enabled;
    bool voice_dropped;
    s32 loop_count;
};

}
