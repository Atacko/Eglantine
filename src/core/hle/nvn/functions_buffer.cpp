// SPDX-FileCopyrightText: Copyright (c) 2026 seedds (nxnative)
// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT

#include <algorithm>
#include <array>
#include <atomic>

#include "common/boot_counter.h"
#include "common/logging.h"
#include "core/hle/nvn/hle_call.h"
#include "core/hle/nvn/hle_runtime.h"

namespace Core::NvnHle::Hle {

bool FindMemoryPoolBySerial(u64 serial, u64& pool_va, u32& flags);

namespace {

constexpr u64 BbDevice = 0x00;
constexpr u64 BbPool = 0x08;
constexpr u64 BbOffset = 0x10;
constexpr u64 BbSize = 0x18;
constexpr u64 BbBytes = 0x20;

constexpr u32 PoolCpuNoAccess = 0x1;
constexpr u32 PoolPhysical = 0x100;
constexpr u32 PoolVirtual = 0x200;

constexpr u64 BufferObjectBytes = 0x30;

void nvnBufferBuilderSetDefaults(Call& c) {
    const u64 builder = c.args.NextPointer();
    const u64 device = c.Load<u64>(builder + BbDevice);
    c.Zero(builder, BbBytes);
    c.Store<u64>(builder + BbDevice, device);
}

void nvnBufferBuilderSetDevice(Call& c) {
    const u64 builder = c.args.NextPointer();
    c.Store<u64>(builder + BbDevice, c.args.NextPointer());
}

void nvnBufferBuilderSetStorage(Call& c) {
    const u64 builder = c.args.NextPointer();
    const u64 pool = c.args.NextPointer();
    const s64 offset = c.args.NextS64();
    const u64 size = c.args.NextU64();
    c.Store<u64>(builder + BbPool, pool);
    c.Store<s64>(builder + BbOffset, offset);
    c.Store<u64>(builder + BbSize, size);
}

void nvnBufferBuilderGetDevice(Call& c) {
    c.ret.SetU64(c.Load<u64>(c.args.NextPointer() + BbDevice));
}

void nvnBufferBuilderGetMemoryPool(Call& c) {
    c.ret.SetU64(c.Load<u64>(c.args.NextPointer() + BbPool));
}

void nvnBufferBuilderGetMemoryOffset(Call& c) {
    c.ret.SetU64(c.Load<u64>(c.args.NextPointer() + BbOffset));
}

void nvnBufferBuilderGetSize(Call& c) {
    c.ret.SetU64(c.Load<u64>(c.args.NextPointer() + BbSize));
}

void nvnBufferInitialize(Call& c) {
    const u64 buffer = c.args.NextPointer();
    const u64 builder = c.args.NextPointer();
    const u64 pool = c.Load<u64>(builder + BbPool);
    const u64 offset = c.Load<u64>(builder + BbOffset);
    const u64 size = c.Load<u64>(builder + BbSize);
    const auto pool_info = c.rec.GetMemoryPool(pool);
    if (pool_info && (pool_info->flags & PoolPhysical) != 0) {
        c.Zero(buffer, BufferObjectBytes);
        c.ret.SetBool(false);
        return;
    }
    if (!pool_info) {
        c.Zero(buffer, BufferObjectBytes);
    }
    if (!pool_info || !c.rec.BufferInitialize(buffer, pool, offset, size)) {
        static Common::BootCounter logged;
        if (logged.First()) {
            LOG_WARNING(Core,
                        "[nvn] BufferInitialize failed (pool {:#x} offset {:#x} size {:#x}): the "
                        "pool is not an initialized memory pool",
                        pool, offset, size);
        }
        c.ret.SetBool(false);
        return;
    }
    const u32 pool_offset = c.runtime.device.buffer_pool_offset.load(std::memory_order_relaxed);
    if (pool_offset != 0) {
        c.Store<u64>(buffer + pool_offset, pool);
    }
    c.ret.SetBool(true);
}

void nvnBufferFinalize(Call& c) {
    c.rec.BufferFinalize(c.args.NextPointer());
}

void nvnBufferSetDebugLabel(Call& c) {
    static_cast<void>(c);
}

template <bool Map>
bool TryBufferAddress(VideoCommon::Nvn::Recorder& rec, u64& x0, const std::array<u64, 4>&) {
    const auto info = rec.TryGetBuffer(x0);
    if (!info) {
        return false;
    }
    x0 = Map && (info->pool_flags & (PoolCpuNoAccess | PoolVirtual)) != 0 ? 0 : info->address;
    return true;
}

void nvnBufferGetAddress(Call& c) {
    const auto info = c.rec.GetBuffer(c.args.NextPointer());
    c.ret.SetU64(info ? info->address : 0);
}

void nvnBufferMap(Call& c) {
    const auto info = c.rec.GetBuffer(c.args.NextPointer());
    if (!info || (info->pool_flags & (PoolCpuNoAccess | PoolVirtual)) != 0) {
        c.ret.SetU64(0);
        return;
    }
    c.ret.SetU64(info->address);
}

void nvnBufferFlushMappedRange(Call& c) {
    const auto info = c.rec.GetBuffer(c.args.NextPointer());
    const s64 offset = c.args.NextS64();
    const u64 size = c.args.NextU64();
    if (info && offset >= 0 && static_cast<u64>(offset) < info->size) {
        NoteMappedRangeWritten(c, info->address + static_cast<u64>(offset),
                               (std::min)(size, info->size - static_cast<u64>(offset)));
    }
}

void nvnBufferInvalidateMappedRange(Call& c) {
    const auto info = c.rec.GetBuffer(c.args.NextPointer());
    const s64 offset = c.args.NextS64();
    const u64 size = c.args.NextU64();
    if (info && offset >= 0 && static_cast<u64>(offset) < info->size) {
        InvalidateMappedRange(c, info->address + static_cast<u64>(offset),
                              (std::min)(size, info->size - static_cast<u64>(offset)));
    }
}

void nvnBufferGetMemoryPool(Call& c) {
    const auto info = c.rec.GetBuffer(c.args.NextPointer());
    u64 pool_va = 0;
    u32 flags = 0;
    if (info && FindMemoryPoolBySerial(info->pool_serial, pool_va, flags)) {
        c.ret.SetU64(pool_va);
        return;
    }
    c.ret.SetU64(0);
}

void nvnBufferGetMemoryOffset(Call& c) {
    const auto info = c.rec.GetBuffer(c.args.NextPointer());
    c.ret.SetU64(info ? info->offset : 0);
}

void nvnBufferGetSize(Call& c) {
    const auto info = c.rec.GetBuffer(c.args.NextPointer());
    c.ret.SetU64(info ? info->size : 0);
}

void nvnBufferGetDebugID(Call& c) {
    c.ret.SetU64(0);
}

}

void RegisterBufferFunctions(Registry& registry) {
    NVN_HLE(registry, nvnBufferBuilderSetDefaults);
    NVN_HLE(registry, nvnBufferBuilderSetDevice);
    NVN_HLE(registry, nvnBufferBuilderSetStorage);
    NVN_HLE(registry, nvnBufferBuilderGetDevice);
    NVN_HLE(registry, nvnBufferBuilderGetMemoryPool);
    NVN_HLE(registry, nvnBufferBuilderGetMemoryOffset);
    NVN_HLE(registry, nvnBufferBuilderGetSize);
    NVN_HLE(registry, nvnBufferInitialize);
    NVN_HLE(registry, nvnBufferFinalize);
    NVN_HLE(registry, nvnBufferSetDebugLabel);
    registry.Add<&nvnBufferGetAddress>("nvnBufferGetAddress", &TryBufferAddress<false>);
    registry.Add<&nvnBufferMap>("nvnBufferMap", &TryBufferAddress<true>);
    NVN_HLE(registry, nvnBufferGetMemoryPool);
    NVN_HLE(registry, nvnBufferGetMemoryOffset);
    NVN_HLE(registry, nvnBufferGetSize);
    NVN_HLE(registry, nvnBufferGetDebugID);
    NVN_HLE(registry, nvnBufferFlushMappedRange);
    NVN_HLE(registry, nvnBufferInvalidateMappedRange);
}

}
