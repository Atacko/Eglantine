// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <string>

#include "audio_core/common/common.h"
#include "audio_core/common/wave_buffer.h"
#include "audio_core/renderer/command/icommand.h"
#include "common/common_types.h"

namespace AudioCore::ADSP::AudioRenderer {
class CommandListProcessor;
}

namespace AudioCore::Renderer {

struct AdpcmDataSourceVersion1Command : ICommand {
    void Dump(const AudioRenderer::CommandListProcessor& processor, std::string& string) override;

    void Process(const AudioRenderer::CommandListProcessor& processor) override;

    bool Verify(const AudioRenderer::CommandListProcessor& processor) override;

    SrcQuality src_quality;
    s16 output_index;
    u16 flags;
    u32 sample_rate;
    f32 pitch;
    std::array<WaveBufferVersion2, MaxWaveBuffers> wave_buffers;
    CpuAddr voice_state;
    CpuAddr data_address;
    u64 data_size;
};

struct AdpcmDataSourceVersion2Command : ICommand {
    void Dump(const AudioRenderer::CommandListProcessor& processor, std::string& string) override;

    void Process(const AudioRenderer::CommandListProcessor& processor) override;

    bool Verify(const AudioRenderer::CommandListProcessor& processor) override;

    SrcQuality src_quality;
    s16 output_index;
    u16 flags;
    u32 sample_rate;
    f32 pitch;
    s8 channel_index;
    s8 channel_count;
    std::array<WaveBufferVersion2, MaxWaveBuffers> wave_buffers;
    CpuAddr voice_state;
    CpuAddr data_address;
    u64 data_size;
};

}
