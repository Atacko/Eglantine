// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2019 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <functional>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>
#include <variant>

#include "common/bounded_threadsafe_queue.h"
#include "common/polyfill_thread.h"
#include "video_core/nx2_gpu_latency.h"
#include "video_core/nx2_hazard.h"
#include "video_core/nx2_timeline.h"
#include "video_core/dma_pusher.h"
#include "video_core/framebuffer_config.h"

namespace Tegra {
struct FramebufferConfig;
namespace Control {
class Scheduler;
}
}

namespace Core {
namespace Frontend {
class GraphicsContext;
}
class System;
}

namespace VideoCore {
class RasterizerInterface;
class RendererBase;
}

namespace VideoCommon::GPUThread {

struct SubmitListCommand final {
    explicit SubmitListCommand(s32 channel_, Tegra::CommandList&& entries_)
        : channel{channel_}, entries{std::move(entries_)},
          epoch{VideoCommon::Nx2Hazard::CurrentEpoch()},
          timeline_seq{VideoCommon::Nx2Timeline::OnSubmit(
              static_cast<u32>(entries.command_lists.size()))},
          submit_time{std::chrono::steady_clock::now()},
          guest_waits{VideoCommon::Nx2GpuLatency::GuestWaits()} {}

    s32 channel;
    Tegra::CommandList entries;
    u64 epoch;
    u64 timeline_seq;
    std::chrono::steady_clock::time_point submit_time;
    u64 guest_waits;
};

struct FlushRegionCommand final {
    explicit constexpr FlushRegionCommand(DAddr addr_, u64 size_) : addr{addr_}, size{size_} {}

    DAddr addr;
    u64 size;
};

struct InvalidateRegionCommand final {
    explicit constexpr InvalidateRegionCommand(DAddr addr_, u64 size_) : addr{addr_}, size{size_} {}

    DAddr addr;
    u64 size;
};

struct FlushAndInvalidateRegionCommand final {
    explicit constexpr FlushAndInvalidateRegionCommand(DAddr addr_, u64 size_)
        : addr{addr_}, size{size_} {}

    DAddr addr;
    u64 size;
};

struct GPUTickCommand final {};

struct RunCommand final {
    std::function<void()> func;
    bool before_later_reads{};
    bool touches_mappings{};
};

using CommandData =
    std::variant<std::monostate, SubmitListCommand, FlushRegionCommand, InvalidateRegionCommand,
                 FlushAndInvalidateRegionCommand, GPUTickCommand, RunCommand>;

struct CommandDataContainer {
    CommandDataContainer() = default;

    explicit CommandDataContainer(CommandData&& data_, u64 next_fence_, bool block_)
        : data{std::move(data_)}, fence{next_fence_}, block(block_) {}

    CommandData data;
    u64 fence{};
    bool block{};
};

struct SynchState final {
    using CommandQueue = Common::SPSCQueue<CommandDataContainer>;
    std::mutex write_lock;
    CommandQueue queue;
    u64 last_fence{};
    std::atomic<u64> signaled_fence{};
    std::condition_variable_any cv;
};

class ThreadManager final {
public:
    explicit ThreadManager(Core::System& system_);
    ~ThreadManager();

    void StartThread(VideoCore::RendererBase& renderer, Core::Frontend::GraphicsContext& context,
                     Tegra::Control::Scheduler& scheduler);

    void SubmitList(s32 channel, Tegra::CommandList&& entries, bool is_async);

    void FlushRegion(DAddr addr, u64 size, bool is_async);

    void InvalidateRegion(DAddr addr, u64 size);

    void FlushAndInvalidateRegion(DAddr addr, u64 size, bool is_async);

    void TickGPU(bool is_async);

    void Run(std::function<void()>&& func, bool is_async, bool before_later_reads = false,
             bool touches_mappings = false);

    void NotifyShutdown();

    void RequestStop();

private:
    u64 PushCommand(CommandData&& command_data, bool block, bool is_async);

    Core::System& system;
    VideoCore::RasterizerInterface* rasterizer = nullptr;
    SynchState state;
    std::jthread thread;
};

}
