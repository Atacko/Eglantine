// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <memory>

#include "audio_core/common/common.h"
#include "common/common_types.h"

namespace AudioCore::Renderer {
class MemoryPoolInfo {
public:
    enum class Location {
        CPU = 1,
        DSP = 2,
    };

    enum class State {
        Invalid,
        Acquired,
        RequestDetach,
        Detached,
        RequestAttach,
        Attached,
        Released,
    };

    enum class ResultState {
        Success,
        BadParam,
        MapFailed,
        InUse,
    };

    struct InParameter {
         u64 address;
         u64 size;
         State state;
         bool in_use;
         char unk18[0x8];
    };
    static_assert(sizeof(InParameter) == 0x20, "MemoryPoolInfo::InParameter has the wrong size!");

    struct OutStatus {
         State state;
         char unk04[0xC];
    };
    static_assert(sizeof(OutStatus) == 0x10, "MemoryPoolInfo::OutStatus has the wrong size!");

    MemoryPoolInfo() = default;
    MemoryPoolInfo(Location location_) : location{location_} {}

    CpuAddr GetCpuAddress() const;

    CpuAddr GetDspAddress() const;

    u64 GetSize() const;

    Location GetLocation() const;

    void SetCpuAddress(CpuAddr address, u64 size);

    void SetDspAddress(CpuAddr address);

    bool Contains(CpuAddr address, u64 size) const;

    bool IsMapped() const;

    CpuAddr Translate(CpuAddr address, u64 size) const;

    void SetUsed(bool used);

    bool IsUsed() const;

private:
    CpuAddr cpu_address{};
    CpuAddr dsp_address{};
    u64 size{};
    Location location{Location::DSP};
    bool in_use{};
};

}
