// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <cstdlib>
#include <utility>
#include <vector>

#include "common/common_types.h"

namespace Tegra {
class MemoryManager;
}

namespace VideoCommon::Nx2FastDraw {

enum class Reason : u8 {
    Register,
    Method,
    ConstantData,
    InlineData,
    OtherEngine,
    Call,
    TickWork,
    Invalidation,
    Fence,
    IndirectReset,
    Frame,
    TextureHeaders,
    DeltaOverflow,
    Map,
    Count,
};

inline constexpr std::array<const char*, static_cast<size_t>(Reason::Count)> reason_names{
    "register",      "method",    "constant buffer data", "inline data",
    "other engine",  "deferred call", "tick work",        "invalidation",
    "fence release", "indirect reset", "frame",           "texture header data",
    "delta overflow", "memory map",
};

inline std::atomic<bool> g_enabled{true};

[[nodiscard]] inline bool Enabled() {
    static const bool env_enabled = [] {
        const char* const value = std::getenv("EDEN_NX2_FAST_DRAW");
        return value == nullptr || value[0] != '0';
    }();
    return env_enabled && g_enabled.load(std::memory_order_relaxed);
}

inline void SetEnabledForTest(bool on) {
    g_enabled.store(on, std::memory_order_relaxed);
}

inline std::atomic<bool> g_dynamic_vertex_input{false};

[[nodiscard]] inline bool DynamicVertexInput() {
    return g_dynamic_vertex_input.load(std::memory_order_relaxed);
}

enum class DynamicStateFeature : u32 {
    Extended,
    Extended2,
    Extended2LogicOp,
    Extended3Blend,
    Extended3Enables,
    DynamicVertexInput,
    DepthClampEnable,
    LogicOpEnable,
    LineStippleEnable,
    ColorWriteEnable,
    DepthClampRange,
};

inline std::atomic<u32> g_dynamic_state_features{0};

inline void SetDynamicStateFeatures(u32 features) {
    g_dynamic_state_features.store(features, std::memory_order_relaxed);
}

inline void SetDynamicStateFeaturesForTest(u32 features) {
    g_dynamic_state_features.store(features, std::memory_order_relaxed);
}

inline void SetDynamicVertexInputForTest(bool on) {
    g_dynamic_vertex_input.store(on, std::memory_order_relaxed);
    constexpr u32 bit = u32{1} << static_cast<u32>(DynamicStateFeature::DynamicVertexInput);
    if (on) {
        g_dynamic_state_features.fetch_or(bit, std::memory_order_relaxed);
    } else {
        g_dynamic_state_features.fetch_and(~bit, std::memory_order_relaxed);
    }
}

[[nodiscard]] inline bool DynamicStateEnabled(DynamicStateFeature feature) {
    return (g_dynamic_state_features.load(std::memory_order_relaxed) &
            (u32{1} << static_cast<u32>(feature))) != 0;
}

[[nodiscard]] inline bool DynamicBlendState() {
    return DynamicStateEnabled(DynamicStateFeature::Extended3Blend) &&
           DynamicStateEnabled(DynamicStateFeature::DynamicVertexInput);
}

[[nodiscard]] inline bool VerifyEnabled() {
    static const bool verify = [] {
        const char* const value = std::getenv("EDEN_NX2_FAST_DRAW_VERIFY");
        return value != nullptr && value[0] == '1';
    }();
    return verify;
}

inline std::atomic<u64> g_serial{1};
inline std::atomic<u32> g_last_break{};

inline void Break(Reason reason, u32 method = 0) {
    if (Enabled()) {
        g_serial.fetch_add(1, std::memory_order_relaxed);
        g_last_break.store(static_cast<u32>(reason) | (method << 8), std::memory_order_relaxed);
    }
}

inline u64 Serial() {
    return g_serial.load(std::memory_order_relaxed);
}

class DeviceSpans {
public:
    void Update(const Tegra::MemoryManager& memory, GPUVAddr address, u64 size);

    [[nodiscard]] bool Intersects(DAddr begin, DAddr end) const;

private:
    const Tegra::MemoryManager* memory{};
    GPUVAddr address{};
    u64 size{};
    u64 map_serial{};
    std::vector<std::pair<DAddr, DAddr>> spans;
};

struct Delta {
    static constexpr size_t MaxWrites = 64;

    std::array<u32, 5> binds{};
    std::array<GPUVAddr, MaxWrites> write_begin{};
    std::array<GPUVAddr, MaxWrites> write_end{};
    u32 num_writes{};
    std::array<DAddr, MaxWrites> device_begin{};
    std::array<DAddr, MaxWrites> device_end{};
    u32 num_device_writes{};

    [[nodiscard]] bool Empty() const {
        return num_writes == 0 && (binds[0] | binds[1] | binds[2] | binds[3] | binds[4]) == 0;
    }

    [[nodiscard]] bool Reaches(GPUVAddr address, u64 size, const DeviceSpans& spans) const {
        for (u32 write = 0; write < num_writes; ++write) {
            if (write_begin[write] < address + size && address < write_end[write]) {
                return true;
            }
        }
        for (u32 write = 0; write < num_device_writes; ++write) {
            if (spans.Intersects(device_begin[write], device_end[write])) {
                return true;
            }
        }
        return false;
    }
};

inline Delta g_delta;

inline bool AppendRange(std::array<u64, Delta::MaxWrites>& begins,
                        std::array<u64, Delta::MaxWrites>& ends, u32& count, u64 begin, u64 end) {
    if (count != 0 && ends[count - 1] == begin) {
        ends[count - 1] = end;
        return true;
    }
    if (count == Delta::MaxWrites) {
        return false;
    }
    begins[count] = begin;
    ends[count] = end;
    ++count;
    return true;
}

inline void NoteBind(size_t stage, u32 slot) {
    if (Enabled()) {
        g_delta.binds[stage] |= 1U << slot;
    }
}

inline void NoteConstantData(GPUVAddr begin, GPUVAddr end) {
    if (!Enabled()) {
        return;
    }
    Delta& delta = g_delta;
    if (!AppendRange(delta.write_begin, delta.write_end, delta.num_writes, begin, end)) {
        Break(Reason::DeltaOverflow);
    }
}

inline void NoteDeviceData(DAddr begin, DAddr end) {
    if (!Enabled()) {
        return;
    }
    Delta& delta = g_delta;
    if (!AppendRange(delta.device_begin, delta.device_end, delta.num_device_writes, begin, end)) {
        Break(Reason::DeltaOverflow);
    }
}

}
