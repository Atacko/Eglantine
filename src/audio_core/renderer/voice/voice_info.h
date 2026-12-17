// SPDX-FileCopyrightText: Copyright 2025 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <bitset>

#include "audio_core/common/common.h"
#include "audio_core/common/wave_buffer.h"
#include "audio_core/renderer/behavior/behavior_info.h"
#include "audio_core/renderer/memory/address_info.h"
#include "common/common_types.h"

namespace AudioCore::Renderer {
class PoolMapper;
class VoiceContext;
struct VoiceState;

class VoiceInfo {
public:
    enum class ServerPlayState {
        Started,
        Stopped,
        RequestStop,
        Paused,
    };

    struct Flags {
        u8 IsVoicePlayedSampleCountResetAtLoopPointSupported : 1;
        u8 IsVoicePitchAndSrcSkippedSupported : 1;
    };

    struct WaveBuffer {
        void Copy(WaveBufferVersion1& other) {
            other.buffer = buffer_address.GetReference(true);
            other.buffer_size = buffer_address.GetSize();
            other.start_offset = start_offset;
            other.end_offset = end_offset;
            other.loop = loop;
            other.stream_ended = stream_ended;

            if (context_address.GetCpuAddr()) {
                other.context = context_address.GetReference(true);
                other.context_size = context_address.GetSize();
            } else {
                other.context = CpuAddr(0);
                other.context_size = 0;
            }
        }

        void Copy(WaveBufferVersion2& other) {
            other.buffer = buffer_address.GetReference(true);
            other.buffer_size = buffer_address.GetSize();
            other.start_offset = start_offset;
            other.end_offset = end_offset;
            other.loop_start_offset = loop_start_offset;
            other.loop_end_offset = loop_end_offset;
            other.loop = loop;
            other.loop_count = loop_count;
            other.stream_ended = stream_ended;

            if (context_address.GetCpuAddr()) {
                other.context = context_address.GetReference(true);
                other.context_size = context_address.GetSize();
            } else {
                other.context = CpuAddr(0);
                other.context_size = 0;
            }
        }

        void Initialize() {
            buffer_address.Setup(0, 0);
            context_address.Setup(0, 0);
            start_offset = 0;
            end_offset = 0;
            loop = false;
            stream_ended = false;
            sent_to_DSP = true;
            loop_start_offset = 0;
            loop_end_offset = 0;
            loop_count = 0;
        }
        AddressInfo buffer_address{0, 0};
        AddressInfo context_address{0, 0};
        u32 start_offset{};
        u32 end_offset{};
        bool loop{};
        bool stream_ended{};
        bool sent_to_DSP{true};
        u32 loop_start_offset{};
        u32 loop_end_offset{};
        s32 loop_count{};
    };

    struct WaveBufferInternal {
         CpuAddr address;
         u64 size;
         s32 start_offset;
         s32 end_offset;
         bool loop;
         bool stream_ended;
         bool sent_to_DSP;
         s32 loop_count;
         CpuAddr context_address;
         u64 context_size;
         u32 loop_start;
         u32 loop_end;
    };
    static_assert(sizeof(WaveBufferInternal) == 0x38,
                  "VoiceInfo::WaveBufferInternal has the wrong size!");

    struct BiquadFilterParameter {
         bool enabled;
         std::array<s16, 3> b;
         std::array<s16, 2> a;
    };
    static_assert(sizeof(BiquadFilterParameter) == 0xC,
                  "VoiceInfo::BiquadFilterParameter has the wrong size!");

    struct BiquadFilterParameter2 {
         bool enabled;
         u8 reserved1;
         u8 reserved2;
         u8 reserved3;
         std::array<f32, 3> numerator;
         std::array<f32, 2> denominator;
    };
    static_assert(sizeof(BiquadFilterParameter2) == 0x18,
                  "VoiceInfo::BiquadFilterParameter2 has the wrong size!");

    struct InParameter {
         u32 id;
         u32 node_id;
         bool is_new;
         bool in_use;
         PlayState play_state;
         SampleFormat sample_format;
         u32 sample_rate;
         s32 priority;
         s32 sort_order;
         u32 channel_count;
         f32 pitch;
         f32 volume;
         std::array<BiquadFilterParameter, MaxBiquadFilters> biquads;
         u32 wave_buffer_count;
         u16 wave_buffer_index;
         char unk042[0x6];
         CpuAddr src_data_address;
         u64 src_data_size;
         u32 mix_id;
         u32 splitter_id;
         std::array<WaveBufferInternal, MaxWaveBuffers> wave_buffer_internal;
         std::array<u32, MaxChannels> channel_resource_ids;
         bool clear_voice_drop;
         u8 flush_buffer_count;
         char unk15A[0x2];
         Flags flags;
         char unk15D[0x1];
         SrcQuality src_quality;
         char unk15F[0x11];
    };
    static_assert(sizeof(InParameter) == 0x170, "VoiceInfo::InParameter has the wrong size!");

    struct InParameter2 {
         u32 id;
         u32 node_id;
         bool is_new;
         bool in_use;
         PlayState play_state;
         SampleFormat sample_format;
         u32 sample_rate;
         s32 priority;
         s32 sort_order;
         u32 channel_count;
         f32 pitch;
         f32 volume;
         std::array<BiquadFilterParameter2, MaxBiquadFilters> biquads;
         u32 wave_buffer_count;
         u32 wave_buffer_index;
         u32 reserved1;
         CpuAddr src_data_address;
         u64 src_data_size;
         u32 mix_id;
         u32 splitter_id;
         std::array<WaveBufferInternal, MaxWaveBuffers> wave_buffer_internal;
         std::array<s32, MaxChannels> channel_resource_ids;
         bool clear_voice_drop;
         u8 flush_buffer_count;
         u16 reserved2;
         Flags flags;
         u8 reserved3;
         SrcQuality src_quality;
         u8 reserved4;
         u32 external_context;
         u32 external_context_size;
         u32 reserved5;
         u32 reserved6;
    };
    static_assert(sizeof(InParameter2) == 0x188, "VoiceInfo::InParameter2 has the wrong size!");

    struct OutStatus {
         u64 played_sample_count;
         u32 wave_buffers_consumed;
         bool voice_dropped;
    };
    static_assert(sizeof(OutStatus) == 0x10, "OutStatus::InParameter has the wrong size!");

    VoiceInfo();

    bool RelocatePoolsForSaveState(uintptr_t old_base, MemoryPoolInfo* new_base, u32 count) {
        bool ok = data_address.RelocatePoolForSaveState(old_base, new_base, count);
        for (auto& wave_buffer : wavebuffers) {
            ok &= wave_buffer.buffer_address.RelocatePoolForSaveState(old_base, new_base, count);
            ok &= wave_buffer.context_address.RelocatePoolForSaveState(old_base, new_base, count);
        }
        return ok;
    }

    void Initialize();

    bool ShouldUpdateParameters(const InParameter& params) const;

    void UpdateParameters(BehaviorInfo::ErrorInfo& error_info, const InParameter& params,
                          const PoolMapper& pool_mapper, const BehaviorInfo& behavior);

    void UpdatePlayState(PlayState state);

    void UpdateSrcQuality(SrcQuality quality);

    void UpdateWaveBuffers(std::span<std::array<BehaviorInfo::ErrorInfo, 2>> error_infos,
                           u32 error_count, const InParameter& params,
                           std::span<VoiceState*> voice_states, const PoolMapper& pool_mapper,
                           const BehaviorInfo& behavior);

    void UpdateWaveBuffer(std::span<BehaviorInfo::ErrorInfo> error_info, WaveBuffer& wave_buffer,
                          const WaveBufferInternal& wave_buffer_internal,
                          SampleFormat sample_format, bool valid, const PoolMapper& pool_mapper,
                          const BehaviorInfo& behavior);

    bool ShouldUpdateWaveBuffer(const WaveBufferInternal& wave_buffer_internal) const;

    void WriteOutStatus(OutStatus& out_status, const InParameter& in_params,
                        std::span<VoiceState*> voice_states);

    bool ShouldSkip() const;

    bool HasAnyConnection() const;

    void FlushWaveBuffers(u32 flush_count, std::span<VoiceState*> voice_states, s8 channel_count);

    bool UpdateParametersForCommandGeneration(std::span<VoiceState*> voice_states);

    bool UpdateForCommandGeneration(VoiceContext& voice_context);

    void ResetResources(VoiceContext& voice_context) const;

    bool in_use{};
    bool is_new{};
    bool was_playing{};
    SampleFormat sample_format{};
    u32 sample_rate{};
    s8 channel_count{};
    u32 id{};
    u32 node_id{};
    u32 mix_id{};
    ServerPlayState current_play_state{ServerPlayState::Stopped};
    ServerPlayState last_play_state{ServerPlayState::Started};
    s32 priority{};
    s32 sort_order{};
    f32 pitch{};
    f32 volume{};
    f32 prev_volume{};
    std::array<BiquadFilterParameter, MaxBiquadFilters> biquads{};
    std::array<BiquadFilterParameter2, MaxBiquadFilters> biquads_float{};
    bool use_float_biquads{};
    u32 wave_buffer_count{};
    u16 wave_buffer_index{};
    u16 flags{};
    AddressInfo data_address{0, 0};
    std::array<WaveBuffer, MaxWaveBuffers> wavebuffers{};
    std::array<u32, MaxChannels> channel_resource_ids{};
    s32 splitter_id{UnusedSplitterId};
    SrcQuality src_quality{SrcQuality::Medium};
    bool voice_dropped{};
    bool data_unmapped{};
    bool buffer_unmapped{};
    std::array<bool, MaxBiquadFilters> biquad_initialized{};
    u8 flush_buffer_count{};
};

}
