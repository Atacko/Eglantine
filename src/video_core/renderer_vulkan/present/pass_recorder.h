// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <functional>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

#include "common/common_types.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {

class PassRecorder {
public:
    struct ReplayHooks {
        std::function<void(u64 seq)> wait_completed;
        std::function<void(u64 seq)> wait_previous;
    };

    explicit PassRecorder(Scheduler& scheduler_) noexcept : scheduler{&scheduler_} {}
    explicit PassRecorder(ReplayHooks hooks_) : hooks{std::move(hooks_)} {}

    PassRecorder(const PassRecorder&) = delete;
    PassRecorder& operator=(const PassRecorder&) = delete;

    [[nodiscard]] bool IsReplay() const noexcept {
        return scheduler == nullptr;
    }

    void Bind(vk::CommandBuffer cmdbuf_, u64 seq_,
              std::vector<std::shared_ptr<void>>* keepalive_) noexcept {
        cmdbuf = cmdbuf_;
        seq = seq_;
        keepalive = keepalive_;
        bound = true;
    }

    void Unbind() noexcept {
        bound = false;
        seq = 0;
        keepalive = nullptr;
    }

    [[nodiscard]] bool IsBound() const noexcept {
        return bound;
    }

    template <typename T>
        requires std::is_invocable_v<T, vk::CommandBuffer>
    void Record(T&& command) {
        if (scheduler != nullptr) {
            scheduler->Record(std::forward<T>(command));
        } else {
            command(cmdbuf);
        }
    }

    void RequestOutsideRenderPassOperationContext() {
        if (scheduler != nullptr) {
            scheduler->RequestOutsideRenderPassOperationContext();
        }
    }

    void Finish() {
        if (scheduler != nullptr) {
            scheduler->Finish();
        } else if (bound && hooks.wait_previous) {
            hooks.wait_previous(seq);
        }
    }

    [[nodiscard]] u64 CurrentTick() const noexcept {
        return scheduler != nullptr ? scheduler->CurrentTick() : seq;
    }

    void Wait(u64 tick) {
        if (scheduler != nullptr) {
            scheduler->Wait(tick);
        } else if (tick != 0 && (!bound || tick != seq) && hooks.wait_completed) {
            hooks.wait_completed(tick);
        }
    }

    void KeepAlive(std::shared_ptr<void> object) {
        if (scheduler == nullptr && keepalive != nullptr) {
            keepalive->push_back(std::move(object));
        }
    }

private:
    Scheduler* scheduler{};
    ReplayHooks hooks{};
    vk::CommandBuffer cmdbuf{};
    u64 seq{};
    std::vector<std::shared_ptr<void>>* keepalive{};
    bool bound{};
};

}
