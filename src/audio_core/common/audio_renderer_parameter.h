// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <span>

#include "audio_core/renderer/behavior/behavior_info.h"
#include "audio_core/renderer/memory/memory_pool_info.h"
#include "audio_core/renderer/upsampler/upsampler_manager.h"
#include "common/common_types.h"

namespace AudioCore {
enum class ExecutionMode : u8 {
    Auto,
    Manual,
};

struct AudioRendererParameterInternal {
     u32 sample_rate;
     u32 sample_count;
     u32 mixes;
     u32 sub_mixes;
     u32 voices;
     u32 sinks;
     u32 effects;
     u32 perf_frames;
     u8 voice_drop_enabled;
     u8 unk_21;
     u8 rendering_device;
     ExecutionMode execution_mode;
     u32 splitter_infos;
     s32 splitter_destinations;
     u32 external_context_size;
     u32 revision;
};
static_assert(sizeof(AudioRendererParameterInternal) == 0x34,
              "AudioRendererParameterInternal has the wrong size!");

struct AudioRendererSystemContext {
    s32 session_id;
    s8 channels;
    s16 mix_buffer_count;
    Renderer::BehaviorInfo* behavior;
    std::span<s32> depop_buffer;
    Renderer::UpsamplerManager* upsampler_manager;
    Renderer::MemoryPoolInfo* memory_pool_info;
};

}
