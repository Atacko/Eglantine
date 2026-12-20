// SPDX-FileCopyrightText: Copyright (c) 2026 seedds (nxnative)
// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT

#include <bit>
#include <chrono>

#include "common/logging.h"
#include "core/hle/nvn/hle_call.h"
#include "core/hle/nvn/hle_runtime.h"

namespace Core::NvnHle::Hle {
namespace {

constexpr u64 QbDevice = 0x00;
constexpr u64 QbFlags = 0x08;
constexpr u64 QbCommandSize = 0x10;
constexpr u64 QbComputeSize = 0x18;
constexpr u64 QbControlSize = 0x20;
constexpr u64 QbFlushThreshold = 0x28;
constexpr u64 QbMemory = 0x30;
constexpr u64 QbMemorySize = 0x38;
constexpr u64 QbPriority = 0x0C;
constexpr u64 QbCommandSet = 0x14;
constexpr u64 QbComputeSet = 0x15;
constexpr u64 QbControlSet = 0x16;
constexpr u64 QbFlushThresholdSet = 0x17;
constexpr u64 QbRayTracingSet = 0x1C;
constexpr u64 QbRayTracingSize = 0x24;

constexpr s32 DefaultQueuePriority = 100;
constexpr s64 DefaultCommandSize = 0x10000;
constexpr s64 DefaultControlSize = 0x4000;
constexpr s64 DefaultComputeSize = 0x40000;

constexpr u32 QueueFlagNoZcull = 0x2;
constexpr u32 QueueFlagExtraMemory = 0x8;
constexpr u32 QueueFlagNoInternalMemory = 0x10;
constexpr u32 QueueFlagsNoScratch = 0x15;
constexpr u32 DeviceFlagsLargeQueue = 0x300;

constexpr u32 GpuWarpSlots = 576;
constexpr u32 ZcullContextSize = 1;
constexpr u32 ZcullAlignment = 0x1000;

s64 SizeOrDefault(Call& c, u64 builder, u64 set_offset, u64 value_offset, s64 fallback) {
    if (c.Load<u8>(builder + set_offset) == 0) {
        return fallback;
    }
    return c.Load<s32>(builder + value_offset);
}

constexpr u64 AlignUp(u64 value, u64 alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

u64 InternalQueueMemorySize(Call& c, u64 builder) {
    const u32 flags = c.Load<u32>(builder + QbFlags);
    const bool large = (c.runtime.device.flags.load(std::memory_order_relaxed) & DeviceFlagsLargeQueue) != 0;
    const u64 scratch = (flags & QueueFlagsNoScratch) == 0 ? (GpuWarpSlots * 4 + 0x30ffU) & ~0xffU : 0;
    u64 total = ((large ? 0x3800U : 0xe00U) + 0xaffU) & 0x7e00U;
    total += scratch;
    total += (flags & QueueFlagExtraMemory) != 0 ? 0x39500 : 0;
    total += (flags & QueueFlagNoInternalMemory) == 0 ? 0x1000 : 0;
    if (ZcullContextSize != 0 && (flags & QueueFlagNoZcull) == 0) {
        total = AlignUp(total, ZcullAlignment) + AlignUp(ZcullContextSize, ZcullAlignment);
    }
    const u64 compute = static_cast<u64>(
        SizeOrDefault(c, builder, QbComputeSet, QbComputeSize, DefaultComputeSize));
    const u64 slots = compute / (large ? 0x1700 : 0x1100);
    total = AlignUp(total, 0x100) + slots * 0x700 + (slots << (large ? 11 : 9)) + slots * 0x800;
    return AlignUp(total, 0x100);
}

u64 QueueMemorySize(Call& c, u64 builder) {
    const s64 command = SizeOrDefault(c, builder, QbCommandSet, QbCommandSize, DefaultCommandSize);
    const s64 control = SizeOrDefault(c, builder, QbControlSet, QbControlSize, DefaultControlSize);
    const u64 internal = (c.Load<u32>(builder + QbFlags) & QueueFlagNoInternalMemory) == 0
                             ? AlignUp(InternalQueueMemorySize(c, builder), 0x1000)
                             : 0;
    return static_cast<u64>(command + control) + internal;
}

bool ValidQueueBuilder(Call& c, u64 builder) {
    const auto multiple = [](s64 value, u64 granularity) {
        return static_cast<u64>(value) % granularity == 0;
    };
    const s64 command = SizeOrDefault(c, builder, QbCommandSet, QbCommandSize, DefaultCommandSize);
    if (c.Load<u8>(builder + QbCommandSet) != 0 &&
        (!multiple(command, 0x1000) || static_cast<u32>(command) < 0x10000)) {
        return false;
    }
    if (c.Load<u8>(builder + QbControlSet) != 0) {
        const s64 control = SizeOrDefault(c, builder, QbControlSet, QbControlSize, 0);
        if (control == 0 || std::popcount(static_cast<u64>(control)) > 1 ||
            !multiple(control, 0x1000) || static_cast<u32>(control) < 0x1000) {
            return false;
        }
    }
    if (c.Load<u8>(builder + QbComputeSet) != 0) {
        const s64 compute = SizeOrDefault(c, builder, QbComputeSet, QbComputeSize, 0);
        if (!multiple(compute, 0x100) || (compute != 0 && static_cast<u32>(compute) < 0x4000)) {
            return false;
        }
    }
    const s32 memory_size = static_cast<s32>(c.Load<u64>(builder + QbMemorySize));
    if (memory_size != 0 &&
        ((memory_size & 0xfff) != 0 || (c.Load<u64>(builder + QbMemory) & 0xfff) != 0 ||
         static_cast<u64>(static_cast<s64>(memory_size)) < QueueMemorySize(c, builder))) {
        return false;
    }
    if (c.Load<u8>(builder + QbFlushThresholdSet) != 0) {
        const s64 threshold = SizeOrDefault(c, builder, QbFlushThresholdSet, QbFlushThreshold, 0);
        if (static_cast<u32>(threshold) < 0x1000 ||
            static_cast<u64>(threshold) > static_cast<u64>(command)) {
            return false;
        }
    }
    return true;
}

void nvnQueueBuilderSetDefaults(Call& c) {
    const u64 builder = c.args.NextPointer();
    const u64 device = c.Load<u64>(builder + QbDevice);
    c.Zero(builder, 0x40);
    c.Store<u64>(builder + QbDevice, device);
    c.Store<s32>(builder + QbPriority, DefaultQueuePriority);
}

void nvnQueueBuilderSetDevice(Call& c) {
    const u64 builder = c.args.NextPointer();
    c.Store<u64>(builder + QbDevice, c.args.NextPointer());
}

void nvnQueueBuilderSetFlags(Call& c) {
    const u64 builder = c.args.NextPointer();
    c.Store<u32>(builder + QbFlags, static_cast<u32>(c.args.NextS32()));
}

void SetSize(Call& c, u64 value_offset, u64 set_offset) {
    const u64 builder = c.args.NextPointer();
    c.Store<u32>(builder + value_offset, static_cast<u32>(c.args.NextU64()));
    c.Store<u8>(builder + set_offset, 1);
}

void nvnQueueBuilderSetCommandMemorySize(Call& c) {
    SetSize(c, QbCommandSize, QbCommandSet);
}

void nvnQueueBuilderSetComputeMemorySize(Call& c) {
    SetSize(c, QbComputeSize, QbComputeSet);
}

void nvnQueueBuilderSetControlMemorySize(Call& c) {
    SetSize(c, QbControlSize, QbControlSet);
}

void nvnQueueBuilderSetCommandFlushThreshold(Call& c) {
    SetSize(c, QbFlushThreshold, QbFlushThresholdSet);
}

void nvnQueueBuilderSetRayTracingMemorySize(Call& c) {
    SetSize(c, QbRayTracingSize, QbRayTracingSet);
}

void nvnQueueBuilderGetQueueMemorySize(Call& c) {
    c.ret.SetU64(QueueMemorySize(c, c.args.NextPointer()));
}

void nvnQueueBuilderSetQueueMemory(Call& c) {
    const u64 builder = c.args.NextPointer();
    c.Store<u64>(builder + QbMemory, c.args.NextPointer());
    c.Store<u64>(builder + QbMemorySize, c.args.NextU64());
}

void nvnQueueBuilderSetQueuePriority(Call& c) {
    const u64 builder = c.args.NextPointer();
    c.Store<s32>(builder + QbPriority, c.args.NextS32());
}

void nvnQueueBuilderGetQueuePriority(Call& c) {
    c.ret.SetU32(c.Load<u32>(c.args.NextPointer() + QbPriority));
}

void nvnQueueBuilderGetDevice(Call& c) {
    c.ret.SetU64(c.Load<u64>(c.args.NextPointer() + QbDevice));
}

void nvnQueueBuilderGetFlags(Call& c) {
    c.ret.SetU32(c.Load<u32>(c.args.NextPointer() + QbFlags));
}

void GetSize(Call& c, u64 value_offset, u64 set_offset) {
    const u64 builder = c.args.NextPointer();
    const u64 out = c.args.NextPointer();
    const bool is_set = c.Load<u8>(builder + set_offset) != 0;
    if (out) {
        c.Store<s32>(out, c.Load<s32>(builder + value_offset));
    }
    c.ret.SetBool(is_set);
}

void nvnQueueBuilderGetCommandMemorySize(Call& c) {
    GetSize(c, QbCommandSize, QbCommandSet);
}

void nvnQueueBuilderGetComputeMemorySize(Call& c) {
    GetSize(c, QbComputeSize, QbComputeSet);
}

void nvnQueueBuilderGetControlMemorySize(Call& c) {
    GetSize(c, QbControlSize, QbControlSet);
}

void nvnQueueBuilderGetCommandFlushThreshold(Call& c) {
    GetSize(c, QbFlushThreshold, QbFlushThresholdSet);
}

void nvnQueueBuilderGetRayTracingMemorySize(Call& c) {
    GetSize(c, QbRayTracingSize, QbRayTracingSet);
}

void nvnQueueBuilderGetMemorySize(Call& c) {
    c.ret.SetU64(c.Load<u64>(c.args.NextPointer() + QbMemorySize));
}

void nvnQueueBuilderGetMemory(Call& c) {
    c.ret.SetU64(c.Load<u64>(c.args.NextPointer() + QbMemory));
}

void nvnQueueBuilderNoOp(Call& c) {
    static_cast<void>(c);
}

void nvnQueueBuilderGetZero(Call& c) {
    c.ret.SetU64(0);
}

void nvnQueueInitialize(Call& c) {
    const u64 queue = c.args.NextPointer();
    const u64 builder = c.args.NextPointer();
    if (!ValidQueueBuilder(c, builder)) {
        LOG_WARNING(Core, "[nvn] QueueInitialize {:#x}: the builder's sizes or memory are invalid",
                    queue);
        c.ret.SetBool(false);
        return;
    }
    c.ret.SetBool(c.rec.QueueInitialize(queue));
}

void nvnQueueFinalize(Call& c) {
    c.rec.QueueFinalize(c.args.NextPointer());
}

void nvnQueueSetDebugLabel(Call& c) {
    static_cast<void>(c);
}

void nvnQueueGetError(Call& c) {
    c.ret.SetU32(0);
}

void nvnQueueSubmitCommands(Call& c) {
    const u64 queue = c.args.NextPointer();
    const s32 count = c.args.NextS32();
    const u64 handles = c.args.NextPointer();
    c.rec.QueueSubmitCommands(queue, count, handles);
}

void nvnQueueFlush(Call& c) {
    static_cast<void>(c);
}

void nvnQueueFinish(Call& c) {
    const u64 queue = c.args.NextPointer();
    const u64 seq = c.rec.QueueLastSeq(queue);
    if (seq == 0) {
        return;
    }
    if (c.rec.RequestQueueFinish(seq)) {
        c.runtime.WaitUntil(c.system, [&] { return c.rec.QueueFinishReady(seq); },
                            std::chrono::nanoseconds{-1}, std::source_location::current(), seq);
    } else {
        VideoCommon::Nvn::Recorder& rec = c.rec;
        c.WaitUntil([&rec, seq] { return rec.CompletedSeq() >= seq; }, std::chrono::nanoseconds{-1});
    }
}

void nvnQueueFenceSync(Call& c) {
    const u64 queue = c.args.NextPointer();
    const u64 sync = c.args.NextPointer();
    const u32 condition = c.args.NextU32();
    const u32 flags = c.args.NextU32();
    c.rec.QueueFenceSync(queue, sync, condition, flags);
}

void nvnQueueWaitSync(Call& c) {
    const u64 queue = c.args.NextPointer();
    const u64 sync = c.args.NextPointer();
    const auto state = c.rec.GetSyncState(sync);
    if (state && state->fenced) {
        c.rec.QueueWaitSync(queue, sync);
    }
    c.ret.SetBool(true);
}

void nvnQueueGetTotalMemoryUsed(Call& c) {
    c.ret.SetU64(0);
}

}

void RegisterQueueFunctions(Registry& registry) {
    NVN_HLE(registry, nvnQueueBuilderSetDefaults);
    NVN_HLE(registry, nvnQueueBuilderSetDevice);
    NVN_HLE(registry, nvnQueueBuilderSetFlags);
    NVN_HLE(registry, nvnQueueBuilderSetCommandMemorySize);
    NVN_HLE(registry, nvnQueueBuilderSetComputeMemorySize);
    NVN_HLE(registry, nvnQueueBuilderSetControlMemorySize);
    NVN_HLE(registry, nvnQueueBuilderSetCommandFlushThreshold);
    NVN_HLE(registry, nvnQueueBuilderGetQueueMemorySize);
    NVN_HLE(registry, nvnQueueBuilderSetQueueMemory);
    NVN_HLE(registry, nvnQueueBuilderSetQueuePriority);
    NVN_HLE(registry, nvnQueueBuilderGetQueuePriority);
    NVN_HLE(registry, nvnQueueBuilderGetDevice);
    NVN_HLE(registry, nvnQueueBuilderGetFlags);
    NVN_HLE(registry, nvnQueueBuilderGetCommandMemorySize);
    NVN_HLE(registry, nvnQueueBuilderGetComputeMemorySize);
    NVN_HLE(registry, nvnQueueBuilderGetControlMemorySize);
    NVN_HLE(registry, nvnQueueBuilderGetCommandFlushThreshold);
    NVN_HLE(registry, nvnQueueBuilderGetMemorySize);
    NVN_HLE(registry, nvnQueueBuilderGetMemory);
    registry.Add<&nvnQueueBuilderNoOp>("nvnQueueBuilderSetPrimaryQueue");
    registry.Add<&nvnQueueBuilderGetZero>("nvnQueueBuilderGetPrimaryQueue");
    NVN_HLE(registry, nvnQueueBuilderSetRayTracingMemorySize);
    NVN_HLE(registry, nvnQueueBuilderGetRayTracingMemorySize);
    NVN_HLE(registry, nvnQueueInitialize);
    NVN_HLE(registry, nvnQueueFinalize);
    NVN_HLE(registry, nvnQueueSetDebugLabel);
    NVN_HLE(registry, nvnQueueGetError);
    NVN_HLE(registry, nvnQueueSubmitCommands);
    NVN_HLE(registry, nvnQueueFlush);
    NVN_HLE(registry, nvnQueueFinish);
    NVN_HLE(registry, nvnQueueFenceSync);
    NVN_HLE(registry, nvnQueueWaitSync);
    registry.Add<&nvnQueueGetTotalMemoryUsed>("nvnQueueGetTotalCommandMemoryUsed");
    registry.Add<&nvnQueueGetTotalMemoryUsed>("nvnQueueGetTotalControlMemoryUsed");
    registry.Add<&nvnQueueGetTotalMemoryUsed>("nvnQueueGetTotalComputeMemoryUsed");
    registry.Add<&nvnQueueGetTotalMemoryUsed>("nvnQueueGetTotalRayTracingMemoryUsed");
    registry.Add<&nvnQueueBuilderNoOp>("nvnQueueResetMemoryUsageCounts");
}

}
