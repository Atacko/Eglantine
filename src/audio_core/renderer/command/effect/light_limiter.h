// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <string>

#include "audio_core/renderer/command/icommand.h"
#include "audio_core/renderer/effect/light_limiter.h"
#include "common/common_types.h"

namespace AudioCore::ADSP::AudioRenderer {
class CommandListProcessor;
}

namespace AudioCore::Renderer {

struct LightLimiterVersion1Command : ICommand {
    void Dump(const AudioRenderer::CommandListProcessor& processor, std::string& string) override;

    void Process(const AudioRenderer::CommandListProcessor& processor) override;

    bool Verify(const AudioRenderer::CommandListProcessor& processor) override;

    std::array<s16, MaxChannels> inputs;
    std::array<s16, MaxChannels> outputs;
    LightLimiterInfo::ParameterVersion2 parameter;
    CpuAddr state;
    CpuAddr workbuffer;
    bool effect_enabled;
};

struct LightLimiterVersion2Command : ICommand {
    void Dump(const AudioRenderer::CommandListProcessor& processor, std::string& string) override;

    void Process(const AudioRenderer::CommandListProcessor& processor) override;

    bool Verify(const AudioRenderer::CommandListProcessor& processor) override;

    std::array<s16, MaxChannels> inputs;
    std::array<s16, MaxChannels> outputs;
    LightLimiterInfo::ParameterVersion2 parameter;
    CpuAddr state;
    CpuAddr workbuffer;
    CpuAddr result_state;
    bool effect_enabled;
};

}
