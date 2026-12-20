// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "audio_core/renderer/memory/memory_pool_info.h"
#include "common/common_types.h"

namespace AudioCore::Renderer {

class AddressInfo {
public:
    AddressInfo() = default;
    AddressInfo(CpuAddr cpu_address_, u64 size_) : cpu_address{cpu_address_}, size{size_} {}

    void Setup(CpuAddr cpu_address_, u64 size_) {
        cpu_address = cpu_address_;
        size = size_;
        memory_pool = nullptr;
        dsp_address = 0;
    }

    CpuAddr GetCpuAddr() const {
        return cpu_address;
    }

    void SetPool(MemoryPoolInfo* memory_pool_) {
        memory_pool = memory_pool_;
    }

    u64 GetSize() const {
        return size;
    }

    CpuAddr GetForceMappedDspAddr() const {
        return dsp_address;
    }

    void SetForceMappedDspAddr(CpuAddr dsp_addr) {
        dsp_address = dsp_addr;
    }

    bool HasMappedMemoryPool() const {
        return memory_pool != nullptr && memory_pool->GetDspAddress() != 0;
    }

    bool IsMapped() const {
        return HasMappedMemoryPool() || dsp_address != 0;
    }

    bool RelocatePoolForSaveState(uintptr_t old_base, MemoryPoolInfo* new_base, u32 count) {
        if (memory_pool == nullptr) {
            return true;
        }
        const uintptr_t old_ptr = reinterpret_cast<uintptr_t>(memory_pool);
        if (old_ptr < old_base || (old_ptr - old_base) % sizeof(MemoryPoolInfo) != 0 ||
            (old_ptr - old_base) / sizeof(MemoryPoolInfo) >= count) {
            memory_pool = nullptr;
            return false;
        }
        memory_pool = new_base + (old_ptr - old_base) / sizeof(MemoryPoolInfo);
        return true;
    }

    CpuAddr GetReference(bool mark_in_use) {
        if (!HasMappedMemoryPool()) {
            return dsp_address;
        }

        if (mark_in_use) {
            memory_pool->SetUsed(true);
        }

        return memory_pool->Translate(cpu_address, size);
    }

private:
    CpuAddr cpu_address;
    u64 size;
    MemoryPoolInfo* memory_pool;
    CpuAddr dsp_address;
};

}
