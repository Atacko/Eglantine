// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <string>

#include "audio_core/renderer/command/icommand.h"
#include "common/common_types.h"

namespace AudioCore::ADSP::AudioRenderer {
class CommandListProcessor;
}

namespace AudioCore::Renderer {

struct MixRampGroupedCommand : ICommand {
    void Dump(const AudioRenderer::CommandListProcessor& processor, std::string& string) override;

    void Process(const AudioRenderer::CommandListProcessor& processor) override;

    bool Verify(const AudioRenderer::CommandListProcessor& processor) override;

    u8 precision;
    u32 buffer_count;
    std::array<s16, MaxMixBuffers> inputs;
    std::array<s16, MaxMixBuffers> outputs;
    std::array<f32, MaxMixBuffers> prev_volumes;
    std::array<f32, MaxMixBuffers> volumes;
    CpuAddr previous_samples;
};

}
