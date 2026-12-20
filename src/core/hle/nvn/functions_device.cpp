// SPDX-FileCopyrightText: Copyright (c) 2026 seedds (nxnative)
// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <optional>

#include "common/boot_counter.h"
#include "common/logging.h"
#include "common/settings.h"
#include "core/core.h"
#include "core/core_timing.h"
#include "core/hle/nvn/hle_call.h"
#include "core/hle/nvn/hle_runtime.h"
#include "video_core/nvn/timestamp_mode.h"

namespace Core::NvnHle::Hle {
namespace {

constexpr u64 BuilderFlagsOffset = 4;
constexpr u64 BuilderBytes = 0x18;

constexpr u32 ItemAddressRangeReserved = 0x9A;
constexpr u32 DeviceFlagNoAddressReservation = 0x8000'0000;

constexpr std::array<s32, 0xB1> DeviceInfo{
     231, 30, 14, 65536, 256, 8, 32, 4,
     16, 32, 16, 4, 4, 4, 32, 32,
     32, 256, 256, 4, 8, 512, 256, 12,
     576, 4096, 16384, 16, 1024, 1024, 64, 1024,
     2147483647, 65535, 65535, 8, 1048576, 4096, 16, 4096,
     1, 1, 1, 1048576, 16, 2048, 201, 201,
     17, 0, 1, 8, 8, 4, 32, 96,
     32, 128, 65536, 1, 4, 32768, 268435456, 16384,
     32768, 32768, 1, 1, 1, 1, 5, 1,
     1, 1, 1, 1, 1, 16, 2048, 32,
     4096, 65536, 65536, 256, 16384, 262144, 4096, 1,
     4, 2, 0, 4096, 16384, 4096, 128, 32,
     65535, 1, 32, 256, 16, 65535, 65535, 256,
     1, 16, 16, 16, 1, 1, 1, 256,
     0, 16, 8, 16, 32, 31, 536870912, 16777216,
     16777216, 1073741824, 32, 1, 64, 8, 1, 2147483647,
     32, 32, 4194303, 512, 256, 32, 16383, 1,
     8, 0, 0, 4, 256, 16, 0, 1,
     31, 0, 64, 1, 58368, 24576, 0, 256,
     262144, 2, 1, 0, 201, 14, 201, 17,
     163840, 8, 4, 256, 256, 4, 65536, 201,
     5, 1, 0, 63, 1, 0, 1, 0,
     4096,
};

void nvnDeviceBuilderSetDefaults(Call& c) {
    c.Zero(c.args.NextPointer(), BuilderBytes);
}

void nvnDeviceBuilderSetFlags(Call& c) {
    const u64 builder = c.args.NextPointer();
    const s32 flags = c.args.NextS32();
    c.Store<u32>(builder + BuilderFlagsOffset, static_cast<u32>(flags));
}

void nvnDeviceBuilderGetFlags(Call& c) {
    const u64 builder = c.args.NextPointer();
    c.ret.SetU32(c.Load<u32>(builder + BuilderFlagsOffset));
}

void nvnDeviceInitialize(Call& c) {
    const u64 device = c.args.NextPointer();
    const u64 builder = c.args.NextPointer();
    if (!c.rec.DeviceInitialize(device)) {
        c.ret.SetBool(false);
        return;
    }
    c.runtime.device.flags = c.Load<u32>(builder + BuilderFlagsOffset);
    c.runtime.device.window_origin_mode = 0;
    c.runtime.device.depth_mode = 0;
    c.rec.SetDeviceModes(0, 0);
    LOG_INFO(Core, "[nvn] DeviceInitialize {:#x} flags={:#x}", device,
             c.runtime.device.flags.load());
    c.ret.SetBool(true);
}

void nvnDeviceFinalize(Call& c) {
    c.rec.DeviceFinalize(c.args.NextPointer());
}

void nvnDeviceSetDebugLabel(Call& c) {
    static_cast<void>(c);
}

void AcceptCheckpointSetting(Call& c) {
    c.ret.SetBool(true);
}

s32 OlderSdkDeviceInfo(u32 item, s32 value) {
    switch (item) {
    case 0x01:
        return 16;
    case 0x30:
    case 0x9D:
    case 0x9F:
        return 11;
    case 0x3E:
        return 134217728;
    case 0x7F:
    case 0x82:
        return 65535;
    case 0x98:
        return 131072;
    case 0xAB:
    case 0xAC:
    case 0xAE:
        return 0;
    default:
        return value;
    }
}

void nvnDeviceGetInteger(Call& c) {
    static_cast<void>(c.args.NextPointer());
    const u32 item = c.args.NextU32();
    const u64 out = c.args.NextPointer();
    if (const auto sdk = c.runtime.device.SdkInfo()) {
        if (const std::optional<s32> answer = sdk->Get(item)) {
            c.Store<s32>(out, *answer);
            return;
        }
    }
    s32 value = item < DeviceInfo.size() ? DeviceInfo[item] : 0;
    if (item == ItemAddressRangeReserved &&
        (c.runtime.device.flags.load(std::memory_order_relaxed) & DeviceFlagNoAddressReservation) != 0) {
        value = 0;
    }
    const bool older_sdk = c.runtime.device.OlderSdk();
    if (older_sdk) {
        value = OlderSdkDeviceInfo(item, value);
    }
    static std::array<Common::BootCounter, 256> seen;
    if (item < seen.size() && seen[item].First()) {
        LOG_INFO(Core, "[nvn] GetInteger item {:#x} -> {} ({} sdk answers)", item, value,
                 older_sdk ? "1.0.0-generation" : "3.2.0-generation");
    }
    c.Store<s32>(out, value);
}

u64 SignExtend(s32 id) {
    return static_cast<u64>(static_cast<s64>(id));
}

void nvnDeviceGetImageHandle(Call& c) {
    static_cast<void>(c.args.NextPointer());
    c.ret.SetU64(SignExtend(c.args.NextS32()));
}

void nvnDeviceGetSeparateTextureHandle(Call& c) {
    static_cast<void>(c.args.NextPointer());
    c.ret.SetU64(static_cast<u64>(c.args.NextU32()));
}

void nvnDeviceGetSeparateSamplerHandle(Call& c) {
    static_cast<void>(c.args.NextPointer());
    c.ret.SetU64(static_cast<u64>(c.args.NextU32()) << 20);
}

u64 CombinedHandle(s32 texture_id, s32 sampler_id) {
    return SignExtend(texture_id) | SignExtend(sampler_id) << 20;
}

bool TryTextureHandle(VideoCommon::Nvn::Recorder&, u64& result, const std::array<u64, 4>& args) {
    const auto texture_id = static_cast<s32>(args[0]);
    if (texture_id == 0) {
        return false;
    }
    result = CombinedHandle(texture_id, static_cast<s32>(args[1]));
    return true;
}

void nvnDeviceGetTextureHandle(Call& c) {
    static_cast<void>(c.args.NextPointer());
    const s32 texture_id = c.args.NextS32();
    const s32 sampler_id = c.args.NextS32();
    if (texture_id == 0 &&
        c.runtime.device.texture_zero_null_handle.load(std::memory_order_relaxed)) {
        c.ret.SetU64(0);
        return;
    }
    c.ret.SetU64(CombinedHandle(texture_id, sampler_id));
}

void nvnDeviceGetTexelFetchHandle(Call& c) {
    static_cast<void>(c.args.NextPointer());
    c.ret.SetU64(SignExtend(c.args.NextS32()));
}

void nvnDeviceInstallDebugCallback(Call& c) {
    static_cast<void>(c);
}

void nvnDeviceGenerateDebugDomainId(Call& c) {
    c.ret.SetU32(c.runtime.next_debug_domain_id.fetch_add(1));
}

void nvnDeviceSetWindowOriginMode(Call& c) {
    static_cast<void>(c.args.NextPointer());
    const s32 mode = c.args.NextS32();
    c.runtime.device.window_origin_mode = mode;
    c.rec.SetDeviceModes(static_cast<u32>(mode), static_cast<u32>(c.runtime.device.depth_mode.load()));
    LOG_INFO(Core, "[nvn] window origin {}", mode != 0 ? "upper left" : "lower left");
}

void nvnDeviceSetDepthMode(Call& c) {
    static_cast<void>(c.args.NextPointer());
    const s32 mode = c.args.NextS32();
    c.runtime.device.depth_mode = mode;
    c.rec.SetDeviceModes(static_cast<u32>(c.runtime.device.window_origin_mode.load()), static_cast<u32>(mode));
    LOG_INFO(Core, "[nvn] depth mode {}", mode != 0 ? "near=0" : "near=-w");
}

void nvnDeviceGetWindowOriginMode(Call& c) {
    c.ret.SetU32(static_cast<u32>(c.runtime.device.window_origin_mode.load()));
}

void nvnDeviceGetDepthMode(Call& c) {
    c.ret.SetU32(static_cast<u32>(c.runtime.device.depth_mode.load()));
}

void nvnDeviceGetFlags(Call& c) {
    c.ret.SetU32(c.runtime.device.flags);
}

void nvnDeviceRegisterFastClear(Call& c) {
    c.ret.SetBool(true);
}

void nvnDeviceRegisterFastClearIndex(Call& c) {
    c.ret.SetU32(0);
}

void nvnDeviceGetUniformBufferHandle(Call& c) {
    static_cast<void>(c.args.NextPointer());
    const u64 gpu_address = c.args.NextU64();
    const u64 size = c.args.NextU64();
    c.ret.SetU64(((u64{0x1e0000000000} + (size << 41)) & u64{0xffffe00000000000}) |
                 (gpu_address >> 4));
}

void nvnDeviceSetIntermediateShaderCache(Call& c) {
    static_cast<void>(c);
}

void nvnDeviceFinalizeCommandHandle(Call& c) {
    static_cast<void>(c);
}

void nvnDeviceApplyDeferredFinalizes(Call& c) {
    static_cast<void>(c);
}

void nvnDeviceIsExternalDebuggerAttached(Call& c) {
    c.ret.SetBool(false);
}

void nvnSetExternalDebuggerEnabledNVX(Call& c) {
    static_cast<void>(c);
}

bool TraceCall(Common::BootCounter& counter) {
    if (!VideoCommon::Nvn::TimestampTraceEnabled()) {
        return false;
    }
    static_cast<void>(counter.Next());
    return true;
}

void nvnDeviceGetTimestampInNanoseconds(Call& c) {
    static_cast<void>(c.args.NextPointer());
    const u64 counter_data = c.args.NextPointer();
    const u64 field = c.Load<u64>(counter_data + 8);
    static const u64 dk_lr_low = [] {
        const char* value = std::getenv("EDEN_NX2_NVN_DKFRAME");
        return value != nullptr ? static_cast<u64>(std::strtoull(value, nullptr, 16)) : u64{0};
    }();
    if (dk_lr_low != 0 && (c.ctx.lr & 0xfff) == dk_lr_low) {
        const u64 fw = c.ctx.r[19];
        const u64 ctl = c.Load<u64>(fw + 0x218);
        static std::atomic<u64> last_acquire_ns{};
        static std::atomic<u64> last_sync_ns{};
        const u64 acquire_ns = c.runtime.acquire_wait_ns.load(std::memory_order_relaxed);
        const u64 sync_ns = c.runtime.sync_wait_ns.load(std::memory_order_relaxed);
        const u64 acquire_wait_us = (acquire_ns - last_acquire_ns.exchange(acquire_ns)) / 1000;
        const u64 sync_wait_us = (sync_ns - last_sync_ns.exchange(sync_ns)) / 1000;
        LOG_INFO(Core,
                 "[nvn] dkframe acquire_wait_us={} sync_wait_us={} fw={:#x} present={} guest_ns={} report_ns={} frame_start_ticks={} "
                 "cost_ticks={} fps_e0={} interval_88={} flags_1ca={}/{} ctl: target_50={} "
                 "ceil_54={} cool_4c={} cnt_48={} cfg: margin_14={} hyst_18={} cool_1c={} min_20={} "
                 "max_24={} step_28={} legacy: min_0={} max_4={} margin_8={} hyst_c={} cool_10={} "
                 "cur_40={} ceil_44={} cnt_48={} cooldown_4c={}",
                 acquire_wait_us, sync_wait_us, fw,
                 Core::g_nx2_present_count.load(std::memory_order_relaxed),
                 VideoCommon::Nvn::GuestClockNanoseconds(),
                 VideoCommon::Nvn::ReportFieldToNanoseconds(Settings::CurrentProgramIsSwitch2(), field),
                 c.Load<u64>(fw + 0xf0), c.Load<u64>(fw + 0x128), c.Load<s32>(fw + 0xe0),
                 c.Load<s32>(fw + 0x88), c.Load<u8>(fw + 0x1ca), c.Load<u8>(fw + 0x1cb),
                 ctl != 0 ? c.Load<s32>(ctl + 0x50) : -1, ctl != 0 ? c.Load<s32>(ctl + 0x54) : -1,
                 ctl != 0 ? c.Load<s32>(ctl + 0x4c) : -1, ctl != 0 ? c.Load<s32>(ctl + 0x48) : -1,
                 ctl != 0 ? c.Load<f32>(ctl + 0x14) : -1.0f, ctl != 0 ? c.Load<s32>(ctl + 0x18) : -1,
                 ctl != 0 ? c.Load<s32>(ctl + 0x1c) : -1, ctl != 0 ? c.Load<s32>(ctl + 0x20) : -1,
                 ctl != 0 ? c.Load<s32>(ctl + 0x24) : -1, ctl != 0 ? c.Load<s32>(ctl + 0x28) : -1,
                 ctl != 0 ? c.Load<s32>(ctl + 0x00) : -1, ctl != 0 ? c.Load<s32>(ctl + 0x04) : -1,
                 ctl != 0 ? c.Load<s32>(ctl + 0x08) : -1, ctl != 0 ? c.Load<s32>(ctl + 0x0c) : -1,
                 ctl != 0 ? c.Load<s32>(ctl + 0x10) : -1, ctl != 0 ? c.Load<s32>(ctl + 0x40) : -1,
                 ctl != 0 ? c.Load<s32>(ctl + 0x44) : -1, ctl != 0 ? c.Load<s32>(ctl + 0x48) : -1,
                 ctl != 0 ? c.Load<s32>(ctl + 0x4c) : -1);
    }
    const u64 result =
        VideoCommon::Nvn::ReportFieldToNanoseconds(Settings::CurrentProgramIsSwitch2(), field);
    static Common::BootCounter calls;
    static std::atomic<u64> last{};
    if (TraceCall(calls)) {
        const u64 previous = last.exchange(result, std::memory_order_relaxed);
        LOG_INFO(Core,
                 "[nvn] tstrace GetTimestamp present={} lr={:#x} report={:#x} counter={} field={} "
                 "ns={} (delta to the previous call {}, report is {} us behind the guest clock)",
                 Core::g_nx2_present_count.load(std::memory_order_relaxed), c.ctx.lr, counter_data,
                 c.Load<u64>(counter_data), field, result, static_cast<s64>(result - previous),
                 (static_cast<s64>(VideoCommon::Nvn::GuestClockNanoseconds()) -
                  static_cast<s64>(result)) /
                     1000);
    }
    c.ret.SetU64(result);
}

void nvnDeviceGetCurrentTimestampInNanoseconds(Call& c) {
    const u64 result = VideoCommon::Nvn::GuestClockNanoseconds();
    static Common::BootCounter calls;
    static std::atomic<u64> last{};
    if (TraceCall(calls)) {
        const u64 previous = last.exchange(result, std::memory_order_relaxed);
        LOG_INFO(Core,
                 "[nvn] tstrace GetCurrentTimestamp present={} lr={:#x} ns={} (delta to the previous "
                 "call {})",
                 Core::g_nx2_present_count.load(std::memory_order_relaxed), c.ctx.lr, result,
                 static_cast<s64>(result - previous));
    }
    c.ret.SetU64(result);
}

void nvnDeviceCalculateAccelerationStructureMemoryRequirements(Call& c) {
    static_cast<void>(c.args.NextPointer());
    const u64 info = c.args.NextPointer();
    const u64 size_out = c.args.NextPointer();
    const u64 scratch_out = c.args.NextPointer();
    const u64 update_out = c.args.NextPointer();
    constexpr u32 GeometryInstances = 3;
    constexpr u64 InstanceBytes = 0x130;
    constexpr u64 InstanceScratchBytes = 0x70;
    constexpr u64 HeaderBytes = 0x1000;
    constexpr u64 FallbackBytes = 0x100000;

    u64 size = FallbackBytes;
    u64 scratch = FallbackBytes;
    const u64 geometries = info != 0 ? c.Load<u64>(info + 0x08) : 0;
    const u64 count = info != 0 ? c.Load<u64>(info + 0x10) : 0;
    const u32 type = geometries != 0 ? c.Load<u32>(geometries) : 0;
    if (count == 1 && type == GeometryInstances) {
        const u64 instances = std::min<u64>(c.Load<u64>(geometries + 0x10), 1u << 24);
        size = HeaderBytes + instances * InstanceBytes;
        scratch = instances * InstanceScratchBytes;
    } else {
        static std::atomic<bool> logged{};
        if (!logged.exchange(true, std::memory_order_relaxed)) {
            LOG_WARNING(Core,
                        "[nvn] nvnDeviceCalculateAccelerationStructureMemoryRequirements: {} "
                        "geometries of type {}, answering {:#x} bytes",
                        count, type, FallbackBytes);
        }
    }
    if (size_out != 0) {
        c.Store<u64>(size_out, size);
    }
    if (scratch_out != 0) {
        c.Store<u64>(scratch_out, scratch);
    }
    if (update_out != 0) {
        c.Store<u64>(update_out, 0);
    }
}

}

void RegisterDeviceFunctions(Registry& registry) {
    NVN_HLE(registry, nvnDeviceCalculateAccelerationStructureMemoryRequirements);
    NVN_HLE(registry, nvnDeviceBuilderSetDefaults);
    NVN_HLE(registry, nvnDeviceBuilderSetFlags);
    NVN_HLE(registry, nvnDeviceBuilderGetFlags);
    NVN_HLE(registry, nvnDeviceInitialize);
    NVN_HLE(registry, nvnDeviceFinalize);
    NVN_HLE(registry, nvnDeviceSetDebugLabel);
    registry.Add<&AcceptCheckpointSetting>("nvnDeviceSetAutomaticCheckpointsEnable");
    registry.Add<&AcceptCheckpointSetting>("nvnDeviceSetAutomaticCheckpointsSamplingInterval");
    registry.Add<&AcceptCheckpointSetting>("nvnDeviceSetAutomaticCheckpointsByDebugGroup");
    registry.Add<&AcceptCheckpointSetting>("nvnDeviceSetCheckpointCallStacksEnable");
    registry.Add<&AcceptCheckpointSetting>("nvnDeviceSetCheckpointMaxCallStacksDepth");
    registry.Add<&AcceptCheckpointSetting>("nvnDeviceSetAutomaticCheckpointsMask");
    NVN_HLE(registry, nvnDeviceGetInteger);
    NVN_HLE(registry, nvnDeviceGetCurrentTimestampInNanoseconds);
    NVN_HLE(registry, nvnDeviceSetIntermediateShaderCache);
    registry.Add<&nvnDeviceGetTextureHandle>("nvnDeviceGetTextureHandle", &TryTextureHandle);
    NVN_HLE(registry, nvnDeviceGetTexelFetchHandle);
    NVN_HLE(registry, nvnDeviceGetImageHandle);
    NVN_HLE(registry, nvnDeviceInstallDebugCallback);
    NVN_HLE(registry, nvnDeviceGenerateDebugDomainId);
    NVN_HLE(registry, nvnDeviceSetWindowOriginMode);
    NVN_HLE(registry, nvnDeviceSetDepthMode);
    registry.Add<&nvnDeviceRegisterFastClear>("nvnDeviceRegisterFastClearColor");
    registry.Add<&nvnDeviceRegisterFastClear>("nvnDeviceRegisterFastClearColori");
    registry.Add<&nvnDeviceRegisterFastClear>("nvnDeviceRegisterFastClearColorui");
    registry.Add<&nvnDeviceRegisterFastClear>("nvnDeviceRegisterFastClearDepth");
    registry.Add<&nvnDeviceRegisterFastClear>("nvnDeviceRegisterFastClearStencil");
    registry.Add<&nvnDeviceRegisterFastClearIndex>("nvnDeviceRegisterFastClearColorIndex");
    registry.Add<&nvnDeviceRegisterFastClearIndex>("nvnDeviceRegisterFastClearColoriIndex");
    registry.Add<&nvnDeviceRegisterFastClearIndex>("nvnDeviceRegisterFastClearColoruiIndex");
    registry.Add<&nvnDeviceRegisterFastClearIndex>("nvnDeviceRegisterFastClearDepthIndex");
    registry.Add<&nvnDeviceRegisterFastClearIndex>("nvnDeviceRegisterFastClearStencilIndex");
    NVN_HLE(registry, nvnDeviceGetUniformBufferHandle);
    NVN_HLE(registry, nvnDeviceGetWindowOriginMode);
    NVN_HLE(registry, nvnDeviceGetDepthMode);
    NVN_HLE(registry, nvnDeviceGetTimestampInNanoseconds);
    NVN_HLE(registry, nvnDeviceApplyDeferredFinalizes);
    NVN_HLE(registry, nvnDeviceFinalizeCommandHandle);
    NVN_HLE(registry, nvnDeviceGetSeparateTextureHandle);
    NVN_HLE(registry, nvnDeviceGetSeparateSamplerHandle);
    NVN_HLE(registry, nvnDeviceIsExternalDebuggerAttached);
    NVN_HLE(registry, nvnDeviceGetFlags);
    NVN_HLE(registry, nvnSetExternalDebuggerEnabledNVX);
}

}
