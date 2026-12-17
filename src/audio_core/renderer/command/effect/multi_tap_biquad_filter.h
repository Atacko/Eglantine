// SPDX-FileCopyrightText: Copyright 2025 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <string>

#include "audio_core/renderer/command/icommand.h"
#include "audio_core/renderer/voice/voice_info.h"
#include "common/common_types.h"

namespace AudioCore::ADSP::AudioRenderer {
class CommandListProcessor;
}

namespace AudioCore::Renderer {

struct MultiTapBiquadFilterCommand : ICommand {
    void Dump(const AudioRenderer::CommandListProcessor& processor, std::string& string) override;

    void Process(const AudioRenderer::CommandListProcessor& processor) override;

    bool Verify(const AudioRenderer::CommandListProcessor& processor) override;

    s16 input;
    s16 output;
    std::array<VoiceInfo::BiquadFilterParameter, MaxBiquadFilters> biquads;
    std::array<VoiceInfo::BiquadFilterParameter2, MaxBiquadFilters> biquads_float;
    std::array<CpuAddr, MaxBiquadFilters> states;
    std::array<bool, MaxBiquadFilters> needs_init;
    u8 filter_tap_count;
    bool use_float_coefficients;
};

}
