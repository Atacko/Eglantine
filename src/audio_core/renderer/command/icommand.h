// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>

#include "audio_core/common/common.h"
#include "common/common_types.h"

namespace AudioCore::ADSP::AudioRenderer {
class CommandListProcessor;
}

namespace AudioCore::Renderer {
using namespace ::AudioCore::ADSP;

enum class CommandId : u8 {
     Invalid,
     DataSourcePcmInt16Version1,
     DataSourcePcmInt16Version2,
     DataSourcePcmFloatVersion1,
     DataSourcePcmFloatVersion2,
     DataSourceAdpcmVersion1,
     DataSourceAdpcmVersion2,
     Volume,
     VolumeRamp,
     BiquadFilter,
     Mix,
     MixRamp,
     MixRampGrouped,
     DepopPrepare,
     DepopForMixBuffers,
     Delay,
     Upsample,
     DownMix6chTo2ch,
     Aux,
     DeviceSink,
     CircularBufferSink,
     Reverb,
     I3dl2Reverb,
     Performance,
     ClearMixBuffer,
     CopyMixBuffer,
     LightLimiterVersion1,
     LightLimiterVersion2,
     MultiTapBiquadFilter,
     Capture,
     Compressor,
};

constexpr u32 CommandMagic{0xCAFEBABE};

struct ICommand {
    virtual ~ICommand() = default;

    virtual void Dump(const AudioRenderer::CommandListProcessor& processor,
                      std::string& string) = 0;

    virtual void Process(const AudioRenderer::CommandListProcessor& processor) = 0;

    virtual bool Verify(const AudioRenderer::CommandListProcessor& processor) = 0;

    u32 magic{};
    bool enabled{};
    CommandId type{};
    s16 size{};
    u32 estimated_process_time{};
    u32 node_id{};
};

}
