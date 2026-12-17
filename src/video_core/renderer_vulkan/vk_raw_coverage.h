// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <chrono>
#include <span>
#include <string_view>

#include "common/common_types.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {

class Device;
class MemoryAllocator;
class Scheduler;

class RawCoverageRings {
public:
    struct Window {
        std::span<const u8> bytes;
        u64 dispatches{};
        u64 seconds{};
    };

    class Queue {
    public:
        virtual ~Queue() = default;
        [[nodiscard]] virtual u64 CurrentTick() = 0;
        virtual void HostReadBarrier() = 0;
        [[nodiscard]] virtual bool IsDone(u64 tick) = 0;
    };

    explicit RawCoverageRings(const Device& device, MemoryAllocator& allocator,
                              std::string_view path = {});
    ~RawCoverageRings();

    RawCoverageRings(const RawCoverageRings&) = delete;
    RawCoverageRings& operator=(const RawCoverageRings&) = delete;

    [[nodiscard]] bool Valid() const noexcept {
        return valid;
    }

    [[nodiscard]] bool HasNonNullMisses() const noexcept;

    [[nodiscard]] u64 Use(Queue& queue);

    [[nodiscard]] const Window* Poll(std::chrono::steady_clock::time_point now, Queue& queue,
                                     bool force_swap = false);
    void Recycle();

    [[nodiscard]] u64 TailMisses() const;

private:
    struct Ring {
        vk::Buffer buffer;
        u64 address{};
        u64 dispatches{};
        u64 last_tick{};
        u32 present{~0u};
    };

    void Clear(Ring& ring);

    std::array<Ring, 2> rings;
    bool valid{};
    size_t active{};
    bool pending{};
    u64 pending_tick{};
    Window pending_window{};
    std::chrono::steady_clock::time_point window_start;
};

class SchedulerRawCoverageQueue final : public RawCoverageRings::Queue {
public:
    explicit SchedulerRawCoverageQueue(Scheduler& scheduler_) : scheduler{scheduler_} {}

    [[nodiscard]] u64 CurrentTick() override;
    void HostReadBarrier() override;
    [[nodiscard]] bool IsDone(u64 tick) override;

private:
    Scheduler& scheduler;
};

}
