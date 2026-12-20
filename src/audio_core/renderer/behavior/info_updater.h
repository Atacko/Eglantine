// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <span>

#include "common/common_types.h"
#include "core/hle/service/audio/errors.h"

namespace Kernel {
class KProcess;
}

namespace AudioCore::Renderer {
class BehaviorInfo;
class VoiceContext;
class MixContext;
class SinkContext;
class SplitterContext;
class EffectContext;
class MemoryPoolInfo;
class PerformanceManager;

class InfoUpdater {
    struct UpdateDataHeader {
        explicit UpdateDataHeader(u32 revision_) : revision{revision_} {}

         u32 revision;
         u32 behaviour_size{};
         u32 memory_pool_size{};
         u32 voices_size{};
         u32 voice_resources_size{};
         u32 effects_size{};
         u32 mix_size{};
         u32 sinks_size{};
         u32 performance_buffer_size{};
         u32 splitter_size{};
         u32 render_info_size{};
         char unk2C[0x10];
         u32 size{sizeof(UpdateDataHeader)};
    };
    static_assert(sizeof(UpdateDataHeader) == 0x40, "UpdateDataHeader has the wrong size!");

public:
    explicit InfoUpdater(std::span<const u8> input, std::span<u8> output,
                         Kernel::KProcess* process_handle, BehaviorInfo& behaviour);

    bool adopt_attached_pools{};

    Result UpdateVoiceChannelResources(VoiceContext& voice_context);

    Result UpdateVoices(VoiceContext& voice_context, std::span<MemoryPoolInfo> memory_pools,
                        u32 memory_pool_count);

    Result UpdateEffects(EffectContext& effect_context, bool renderer_active,
                         std::span<MemoryPoolInfo> memory_pools, u32 memory_pool_count);

    Result UpdateMixes(MixContext& mix_context, u32 mix_buffer_count, EffectContext& effect_context,
                       SplitterContext& splitter_context);

    Result UpdateSinks(SinkContext& sink_context, std::span<MemoryPoolInfo> memory_pools,
                       u32 memory_pool_count);

    Result UpdateMemoryPools(std::span<MemoryPoolInfo> memory_pools, u32 memory_pool_count);

    Result UpdatePerformanceBuffer(std::span<u8> output, u64 output_size,
                                   PerformanceManager* performance_manager);

    Result UpdateBehaviorInfo(BehaviorInfo& behaviour);

    Result UpdateErrorInfo(const BehaviorInfo& behaviour);

    Result UpdateSplitterInfo(SplitterContext& splitter_context);

    Result UpdateRendererInfo(u64 elapsed_frames);

    Result CheckConsumedSize();

private:
    Result UpdateEffectsVersion1(EffectContext& effect_context, bool renderer_active,
                                 std::span<MemoryPoolInfo> memory_pools, u32 memory_pool_count);

    Result UpdateEffectsVersion2(EffectContext& effect_context, bool renderer_active,
                                 std::span<MemoryPoolInfo> memory_pools, u32 memory_pool_count);

    u8 const* input;
    std::span<const u8> input_origin;
    u8* output;
    std::span<u8> output_origin;
    const UpdateDataHeader* in_header;
    UpdateDataHeader* out_header;
    u64 expected_input_size;
    u64 expected_output_size;
    Kernel::KProcess* process_handle;
    BehaviorInfo& behaviour;
};

}
