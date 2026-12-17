// SPDX-FileCopyrightText: Copyright 2025 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstddef>

#include "audio_core/common/common.h"
#include "audio_core/renderer/behavior/behavior_info.h"
#include "audio_core/renderer/memory/address_info.h"
#include "common/common_types.h"
#include "common/fixed_point.h"

namespace AudioCore::Renderer {
struct UpsamplerInfo;
class PoolMapper;

class SinkInfoBase {
public:
    enum class Type : u8 {
        Invalid,
        DeviceSink,
        CircularBufferSink,
    };

    struct DeviceInParameter {
         char name[0x100];
         u32 input_count;
         std::array<s8, MaxChannels> inputs;
         char unk10A[0x1];
         bool downmix_enabled;
         std::array<f32, 4> downmix_coeff;
    };
    static_assert(sizeof(DeviceInParameter) == 0x11C, "DeviceInParameter has the wrong size!");

    struct DeviceState {
         UpsamplerInfo* upsampler_info;
         std::array<Common::FixedPoint<16, 16>, 4> downmix_coeff;
         char unk18[0x18];
    };
    static_assert(sizeof(DeviceState) == 0x30, "DeviceState has the wrong size!");

    struct CircularBufferInParameter {
         u64 cpu_address;
         u32 size;
         u32 input_count;
         u32 sample_count;
         u32 previous_pos;
         SampleFormat format;
         char unk19[0x3];
         std::array<s8, MaxChannels> inputs;
         char unk22[0x6];
    };
    static_assert(offsetof(CircularBufferInParameter, inputs) == 0x1C);
    static_assert(sizeof(CircularBufferInParameter) == 0x28,
                  "CircularBufferInParameter has the wrong size!");

    struct CircularBufferState {
         u32 last_pos2;
         s32 current_pos;
         u32 last_pos;
         char unk0C[0x4];
         AddressInfo address_info;
    };
    static_assert(sizeof(CircularBufferState) == 0x30, "CircularBufferState has the wrong size!");

    struct InParameter {
         Type type;
         bool in_use;
         u32 node_id;
         char unk08[0x18];
        union {
             DeviceInParameter device;
             CircularBufferInParameter circular_buffer;
        };
    };
    static_assert(sizeof(InParameter) == 0x140, "SinkInfoBase::InParameter has the wrong size!");

    struct OutStatus {
         u32 writeOffset;
         char unk04[0x1C];
    };
    static_assert(sizeof(OutStatus) == 0x20, "SinkInfoBase::OutStatus has the wrong size!");

    virtual ~SinkInfoBase() = default;

    virtual void CleanUp();

    virtual void Update(BehaviorInfo::ErrorInfo& error_info, OutStatus& out_status,
                        [[maybe_unused]] const InParameter& in_params,
                        [[maybe_unused]] const PoolMapper& pool_mapper);

    virtual void UpdateForCommandGeneration();

    DeviceState* GetDeviceState();

    Type GetType() const;

    bool IsUsed() const;

    bool ShouldSkip() const;

    u32 GetNodeId() const;

    u8* GetState();

    u8* GetParameter();

protected:
    Type type{Type::Invalid};
    bool in_use{};
    bool buffer_unmapped{};
    u32 node_id{};
    std::array<u8, (std::max)(sizeof(DeviceState), sizeof(CircularBufferState))> state{};
    std::array<u8, (std::max)(sizeof(DeviceInParameter), sizeof(CircularBufferInParameter))>
        parameter{};
};

}
