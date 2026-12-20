// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <memory>
#include <vector>

#include "common/assert.h"
#include "core/core.h"
#include "video_core/control/channel_state.h"
#include "video_core/control/scheduler.h"
#include "video_core/gpu.h"
#include "video_core/gpu_split.h"

namespace Tegra::Control {

void Scheduler::BindChannel(GPU& gpu, s32 bind_id) {
    if (auto& split = VideoCommon::GpuSplit::Get(); split.Active()) {
        split.Defer(
            [this, gpu_ptr = &gpu, bind_id] {
                std::scoped_lock lk{scheduling_guard};
                gpu_ptr->BindChannel(bind_id);
            },
            VideoCommon::GpuSplit::Effect::None, VideoCommon::GpuSplit::FastDrawNeutral);
        return;
    }
    std::scoped_lock lk{scheduling_guard};
    gpu.BindChannel(bind_id);
}

void Scheduler::Push(GPU& gpu, s32 channel, CommandList&& entries) {
    std::shared_ptr<ChannelState> channel_state;
    {
        std::unique_lock lk(scheduling_guard);
        auto it = channels.find(channel);
        ASSERT(it != channels.end());
        channel_state = it->second;
    }
    BindChannel(gpu, channel_state->bind_id);
    channel_state->payload->dma_pusher.Push(std::move(entries));
    channel_state->payload->dma_pusher.DispatchCalls();
    if (channel_state->payload->dma_pusher.HasPendingAcquire() &&
        std::find(pending_channels.begin(), pending_channels.end(), channel_state) ==
            pending_channels.end()) {
        pending_channels.push_back(channel_state);
        any_pending.store(true, std::memory_order_release);
    }
    if (!pending_channels.empty()) {
        ResumePending(gpu);
    }
}

bool Scheduler::ResumePending(GPU& gpu) {
    bool any_moved = false;
    for (bool progress = true; progress;) {
        progress = false;
        for (const auto& state : pending_channels) {
            auto& dma_pusher = state->payload->dma_pusher;
            if (!dma_pusher.system.IsPoweredOn()) {
                return any_moved;
            }
            if (!dma_pusher.HasPendingAcquire() || !dma_pusher.CanResumeAcquire()) {
                continue;
            }
            BindChannel(gpu, state->bind_id);
            dma_pusher.DispatchCalls();
            if (auto& split = VideoCommon::GpuSplit::Get(); split.Active()) {
                split.Publish();
            }
            progress = true;
            any_moved = true;
        }
    }
    if (any_moved) {
        if (auto& split = VideoCommon::GpuSplit::Get(); split.Active()) {
            split.Publish();
        }
    }
    std::erase_if(pending_channels, [&gpu](const auto& state) {
        if (state->payload->dma_pusher.HasPendingAcquire()) {
            return false;
        }
        if (state->closing) {
            const s32 channel = state->bind_id;
            if (auto& split = VideoCommon::GpuSplit::Get(); split.Active()) {
                split.Defer([&gpu, channel] { gpu.ReleaseDispatchedChannel(channel); },
                            VideoCommon::GpuSplit::Effect::None,
                            VideoCommon::GpuSplit::FastDrawNeutral);
            } else {
                gpu.ReleaseDispatchedChannel(channel);
            }
        }
        return true;
    });
    any_pending.store(!pending_channels.empty(), std::memory_order_release);
    return any_moved;
}

void Scheduler::DeclareChannel(std::shared_ptr<ChannelState> new_channel) {
    s32 channel = new_channel->bind_id;
    std::unique_lock lk(scheduling_guard);
    channels.emplace(channel, new_channel);
}

bool Scheduler::CloseChannel(s32 channel) {
    std::scoped_lock lk{scheduling_guard};
    const auto it = channels.find(channel);
    if (it == channels.end()) {
        return false;
    }
    it->second->closing = true;
    const bool drained = std::ranges::find(pending_channels, it->second) == pending_channels.end();
    channels.erase(it);
    return drained;
}

}
