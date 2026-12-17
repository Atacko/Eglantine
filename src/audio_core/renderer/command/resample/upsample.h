// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>

#include "audio_core/renderer/command/icommand.h"
#include "common/common_types.h"

namespace AudioCore::ADSP::AudioRenderer {
class CommandListProcessor;
}

namespace AudioCore::Renderer {

struct UpsampleCommand : ICommand {
    void Dump(const AudioRenderer::CommandListProcessor& processor, std::string& string) override;

    void Process(const AudioRenderer::CommandListProcessor& processor) override;

    bool Verify(const AudioRenderer::CommandListProcessor& processor) override;

    CpuAddr samples_buffer;
    CpuAddr inputs;
    u32 buffer_count;
    u32 unk_20;
    u32 source_sample_count;
    u32 source_sample_rate;
    CpuAddr upsampler_info;
};

}
