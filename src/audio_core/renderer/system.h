// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include "audio_core/renderer/behavior/behavior_info.h"
#include "audio_core/renderer/command/command_processing_time_estimator.h"
#include "audio_core/renderer/effect/effect_context.h"
#include "audio_core/renderer/memory/memory_pool_info.h"
#include "audio_core/renderer/mix/mix_context.h"
#include "audio_core/renderer/performance/performance_manager.h"
#include "audio_core/renderer/sink/sink_context.h"
#include "audio_core/renderer/splitter/splitter_context.h"
#include "audio_core/renderer/upsampler/upsampler_manager.h"
#include "audio_core/renderer/voice/voice_context.h"
#include "common/thread.h"
#include "core/hle/service/audio/errors.h"

namespace Core {
namespace Memory {
class Memory;
}
class System;
}

namespace Kernel {
class KEvent;
class KProcess;
class KTransferMemory;
}

namespace AudioCore {
struct AudioRendererParameterInternal;
namespace ADSP {
class ADSP;
namespace AudioRenderer {
class AudioRenderer;
}
}

namespace Renderer {
using namespace ::AudioCore::ADSP;
class CommandBuffer;

class System {
    enum class State {
        Started = 0,
        Stopped = 2,
    };

public:
    explicit System(Core::System& core, Kernel::KEvent* adsp_rendered_event);

    static u64 GetWorkBufferSize(const AudioRendererParameterInternal& params);

    Result Initialize(const AudioRendererParameterInternal& params,
                      Kernel::KTransferMemory* transfer_memory, u64 transfer_memory_size,
                      Kernel::KProcess* process_handle, u64 applet_resource_user_id,
                      s32 session_id);

    void Finalize();

    void Start();

    void Stop();

    Result Update(std::span<const u8> input, std::span<u8> performance, std::span<u8> output);

    u32 GetRenderingTimeLimit() const;

    void SetRenderingTimeLimit(u32 limit);

    u32 GetSessionId() const;

    u32 GetSampleRate() const;

    u32 GetSampleCount() const;

    u32 GetMixBufferCount() const;

    ExecutionMode GetExecutionMode() const;

    u32 GetRenderingDevice() const;

    bool IsActive() const;

    struct VoiceSaveState {
        u64 pool_base{};
        u32 pool_count{};
        u32 voice_count{};
        u32 info_size{};
        u32 state_size{};
        std::vector<u8> infos;
        std::vector<u8> cpu_states;
        std::vector<u8> dsp_states;
    };
    void CaptureVoicesForSaveState(VoiceSaveState& out);
    bool ValidateVoicesForSaveState(const VoiceSaveState& in, std::string& error);
    bool RestoreVoicesForSaveState(const VoiceSaveState& in, std::string& error);

    std::vector<u8> CaptureRoutingForSaveState();
    bool ValidateRoutingForSaveState(std::span<const u8> data, std::string& error);
    bool RestoreRoutingForSaveState(std::span<const u8> data, std::string& error);

    void SetAdoptAttachedPools(bool adopt) {
        adopt_attached_pools = adopt;
    }

    void SendCommandToDsp();

    u64 GenerateCommand(std::span<u8> command_buffer, u64 command_buffer_size);

    u32 DropVoices(CommandBuffer& command_buffer, u32 estimated_process_time, u32 time_limit);

    f32 GetVoiceDropParameter() const;

    void SetVoiceDropParameter(f32 voice_drop);

private:
    Core::System& core;
    ::AudioCore::ADSP::AudioRenderer::AudioRenderer& audio_renderer;
    bool initialized{};
    std::atomic<bool> active{};
    State state{State::Stopped};
    u32 sample_rate{};
    u32 sample_count{};
    s16 mix_buffer_count{};
    std::span<s32> samples_workbuffer{};
    std::span<s32> depop_buffer{};
    u32 memory_pool_count{};
    std::span<MemoryPoolInfo> memory_pool_workbuffer{};
    MemoryPoolInfo memory_pool_info{};
    std::span<u8> command_workbuffer{};
    u64 command_workbuffer_size{};
    u64 command_buffer_size{};
    UpsamplerManager* upsampler_manager{};
    std::span<UpsamplerInfo> upsampler_infos{};
    u32 upsampler_count{};
    VoiceContext voice_context{};
    MixContext mix_context{};
    EffectContext effect_context{};
    SinkContext sink_context{};
    SplitterContext splitter_context{};
    std::unique_ptr<ICommandProcessingTimeEstimator> command_processing_time_estimator{};
    s32 session_id{};
    s32 voice_channels{};
    Kernel::KEvent* adsp_rendered_event{};
    Common::Event terminate_event{};
    std::mutex lock{};
    Kernel::KProcess* process_handle{};
    u64 applet_resource_user_id{};
    PerformanceManager performance_manager{};
    std::span<u8> performance_workbuffer{};
    std::unique_ptr<u8[]> workbuffer{};
    u64 workbuffer_size{};
    std::span<u8> unk_2A8{};
    u64 unk_2B0{};
    u32 render_time_limit_percent{};
    bool drop_voice{};
    bool reset_command_buffers{};
    ExecutionMode execution_mode{ExecutionMode::Auto};
    u32 render_device{};
    BehaviorInfo behavior{};
    u64 total_ticks_elapsed{};
    u64 ticks_spent_updating{};
    u64 num_command_lists_generated{};
    u64 num_times_updated{};
    std::atomic<u64> frames_elapsed{};
    bool adsp_behind{};
    u32 num_voices_dropped{};
    u64 render_start_tick{};
    f32 drop_voice_param{1.0f};
    bool adopt_attached_pools{};
    void ReplaySavedMixes();
    Result SortReplayedMixes();
    bool CheckVoicesForSaveState(const VoiceSaveState& in, std::string& error) const;
    bool ProcessRoutingForSaveState(std::span<const u8> data, std::string& error, bool apply);
    std::vector<MixInfo::InParameter> pending_mixes;
};

}
}
