// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <span>

#include "audio_core/renderer/behavior/behavior_info.h"
#include "audio_core/renderer/memory/memory_pool_info.h"
#include "common/common_types.h"
#include "core/hle/service/audio/errors.h"

namespace Kernel {
class KProcess;
}

namespace AudioCore::Renderer {
class AddressInfo;

class PoolMapper {
public:
    explicit PoolMapper(Kernel::KProcess* process_handle, bool force_map);
    explicit PoolMapper(Kernel::KProcess* process_handle, std::span<MemoryPoolInfo> pool_infos,
                        u32 pool_count, bool force_map);

    static void ClearUseState(std::span<MemoryPoolInfo> pools, u32 count);

    MemoryPoolInfo* FindMemoryPool(MemoryPoolInfo* pools, u64 count, CpuAddr address,
                                   u64 size) const;

    MemoryPoolInfo* FindMemoryPool(CpuAddr address, u64 size) const;

    bool FillDspAddr(AddressInfo& address_info, MemoryPoolInfo* pools, u32 count) const;

    bool FillDspAddr(AddressInfo& address_info) const;

    bool TryAttachBuffer(BehaviorInfo::ErrorInfo& error_info, AddressInfo& address_info,
                         CpuAddr address, u64 size) const;

    bool IsForceMapEnabled() const;

    Kernel::KProcess* GetProcessHandle(const MemoryPoolInfo* pool) const;

    bool Map(u32 handle, CpuAddr cpu_addr, u64 size) const;

    bool Map(MemoryPoolInfo& pool) const;

    bool Unmap(u32 handle, CpuAddr cpu_addr, u64 size) const;

    bool Unmap(MemoryPoolInfo& pool) const;

    void ForceUnmapPointer(const AddressInfo& address_info) const;

    MemoryPoolInfo::ResultState Update(MemoryPoolInfo& pool,
                                       const MemoryPoolInfo::InParameter& in_params,
                                       MemoryPoolInfo::OutStatus& out_params) const;

    bool InitializeSystemPool(MemoryPoolInfo& pool, const u8* memory, u64 size) const;

private:
    Kernel::KProcess* process_handle{};
    MemoryPoolInfo* pool_infos{};
    u64 pool_count{};
    bool force_map;
};

}
