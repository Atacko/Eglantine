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

struct AuxCommand : ICommand {
    void Dump(const AudioRenderer::CommandListProcessor& processor, std::string& string) override;

    void Process(const AudioRenderer::CommandListProcessor& processor) override;

    bool Verify(const AudioRenderer::CommandListProcessor& processor) override;

    s16 input;
    s16 output;
    CpuAddr send_buffer_info;
    CpuAddr return_buffer_info;
    CpuAddr send_buffer;
    CpuAddr return_buffer;
    u32 count_max;
    u32 write_offset;
    u32 update_count;
    bool effect_enabled;
};

}
