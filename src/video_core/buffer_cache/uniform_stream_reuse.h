// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <span>
#include <type_traits>

#include "common/common_types.h"
#include "video_core/buffer_cache/buffer_bytes_equal.h"
#include "video_core/nx2_draw_stats.h"

namespace VideoCommon {

template <class R>
concept StreamUniformReusable = requires(R& runtime, u32 size) {
    typename R::StreamUniformRef;
    requires std::is_trivially_copyable_v<typename R::StreamUniformRef>;
    { runtime.LastStreamUniformRef() } -> std::same_as<typename R::StreamUniformRef>;
    runtime.RebindStreamUniform(runtime.LastStreamUniformRef(), size);
    { runtime.CurrentTick() } -> std::convertible_to<u64>;
};

inline const bool g_uniform_stream_reuse_enabled = [] {
    const char* const value = std::getenv("EDEN_NX2_UBOREUSE");
    return value == nullptr || value[0] != '0';
}();

[[nodiscard]] inline bool UniformStreamReuseEnabled() noexcept {
    return g_uniform_stream_reuse_enabled;
}

[[nodiscard]] inline bool AdaptiveUniformStreamEnabled() noexcept {
    static constexpr bool enabled = true;
    return enabled;
}

template <class Ref>
class UniformStreamReuse {
public:
    static constexpr u32 MaxBytes = 4096;
    static constexpr size_t NumStages = 5;
    static constexpr size_t NumSlots = 18;

    struct Slot {
        Ref ref{};
        u64 tick{};
        u32 size{};
        u32 misses{};
        u32 cooldown{};
        std::array<u8, MaxBytes> bytes{};
    };

    void Reset() noexcept {
        for (auto& stage : slots) {
            for (Slot& slot : stage) {
                slot.size = 0;
                slot.tick = 0;
                slot.misses = 0;
                slot.cooldown = 0;
            }
        }
        for (Slot& slot : compute_slots) {
            slot.size = 0;
            slot.tick = 0;
        }
    }

    std::array<std::array<Slot, NumSlots>, NumStages> slots{};
    std::array<Slot, NumSlots> compute_slots{};
    std::array<u8, MaxBytes> scratch{};
};

template <class Ref>
[[nodiscard]] inline UniformStreamReuse<Ref>& UniformStreamReuseState() noexcept {
    static UniformStreamReuse<Ref> state;
    return state;
}

template <class Runtime>
inline void ResetUniformStreamReuse() noexcept {
    if constexpr (StreamUniformReusable<Runtime>) {
        UniformStreamReuseState<typename Runtime::StreamUniformRef>().Reset();
    }
}

template <class Runtime, class DeviceMemory>
[[nodiscard]] bool BindSmallUniformReusing(Runtime& runtime, DeviceMemory& device_memory,
                                           size_t stage, u32 index, u32 binding_index,
                                           u64 device_addr, u32 size) {
    using Reuse = UniformStreamReuse<typename Runtime::StreamUniformRef>;
    if (size == 0 || size > Reuse::MaxBytes || stage >= Reuse::NumStages ||
        index >= Reuse::NumSlots) {
        return false;
    }
    Reuse& reuse = UniformStreamReuseState<typename Runtime::StreamUniformRef>();
    typename Reuse::Slot& slot = reuse.slots[stage][index];
    const auto direct_source = [&]() -> const u8* {
        if constexpr (requires { device_memory.GetSpan(device_addr, size); }) {
            return device_memory.GetSpan(device_addr, size);
        }
        return nullptr;
    };
    const bool adaptive = AdaptiveUniformStreamEnabled();
    if (adaptive && slot.cooldown != 0) {
        --slot.cooldown;
        const std::span<u8> span = runtime.BindMappedUniformBuffer(stage, binding_index, size);
        if (const u8* data = direct_source()) {
            std::memcpy(span.data(), data, size);
        } else {
            device_memory.ReadBlockUnsafe(device_addr, span.data(), size);
        }
        return true;
    }
    u8* const scratch = reuse.scratch.data();
    const u8* source = direct_source();
    const bool direct = source != nullptr;
    if (!direct) {
        device_memory.ReadBlockUnsafe(device_addr, scratch, size);
        source = scratch;
    }

    const bool same_bytes =
        slot.size == size && BufferBytesEqual(slot.bytes.data(), source, size);
    const bool same_tick = same_bytes && slot.tick == runtime.CurrentTick();
    if (VideoCommon::Nx2DrawStats::Enabled()) [[unlikely]] {
        VideoCommon::Nx2DrawStats::Note(VideoCommon::Nx2DrawStats::Site::UniformSmallBinds,
                                        same_tick);
        if (same_bytes && !same_tick) {
            VideoCommon::Nx2DrawStats::Note(VideoCommon::Nx2DrawStats::Site::UniformTickMiss,
                                            false);
        }
    }
    if (same_tick) {
        slot.misses = 0;
        runtime.RebindStreamUniform(slot.ref, size);
        return true;
    }
    if (adaptive && !same_bytes && ++slot.misses == 2) {
        slot.misses = 0;
        slot.cooldown = 32;
        slot.size = 0;
        const std::span<u8> span = runtime.BindMappedUniformBuffer(stage, binding_index, size);
        std::memcpy(span.data(), source, size);
        return true;
    }
    if (same_bytes) {
        slot.misses = 0;
    }
    if (direct && !same_bytes) {
        slot.size = size;
        std::memcpy(slot.bytes.data(), source, size);
    }
    const std::span<u8> span = runtime.BindMappedUniformBuffer(stage, binding_index, size);
    std::memcpy(span.data(), direct ? slot.bytes.data() : scratch, size);
    slot.ref = runtime.LastStreamUniformRef();
    slot.tick = runtime.CurrentTick();
    if (!direct && !same_bytes) {
        slot.size = size;
        std::memcpy(slot.bytes.data(), scratch, size);
    }
    return true;
}

template <class Runtime, class DeviceMemory>
[[nodiscard]] bool BindSmallComputeUniformReusing(Runtime& runtime, DeviceMemory& device_memory,
                                                  u32 index, u32 binding_index, u64 device_addr,
                                                  u32 size) {
    using Reuse = UniformStreamReuse<typename Runtime::StreamUniformRef>;
    if (size == 0 || size > Reuse::MaxBytes || index >= Reuse::NumSlots) {
        return false;
    }
    Reuse& reuse = UniformStreamReuseState<typename Runtime::StreamUniformRef>();
    typename Reuse::Slot& slot = reuse.compute_slots[index];
    u8* const scratch = reuse.scratch.data();
    device_memory.ReadBlockUnsafe(device_addr, scratch, size);

    const bool same_bytes =
        slot.size == size && std::memcmp(slot.bytes.data(), scratch, size) == 0;
    if (same_bytes && slot.tick == runtime.CurrentTick()) {
        runtime.RebindStreamUniform(slot.ref, size);
        return true;
    }
    const std::span<u8> span = runtime.BindMappedUniformBuffer(0, binding_index, size);
    std::memcpy(span.data(), scratch, size);
    slot.ref = runtime.LastStreamUniformRef();
    slot.tick = runtime.CurrentTick();
    if (!same_bytes) {
        slot.size = size;
        std::memcpy(slot.bytes.data(), scratch, size);
    }
    return true;
}

}
