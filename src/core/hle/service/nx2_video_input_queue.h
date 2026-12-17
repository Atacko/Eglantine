// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <deque>
#include <optional>
#include <utility>
#include <vector>

#include "common/common_types.h"

namespace Service {

// Match nn::codec's busy response without losing VP9 references. As in Lichii
// #659 and #809, some clients retry on the ready event and others simply advance.
// Keep the refused packet until the next submission tells us which happened.
class Nx2VideoInputQueue {
public:
    struct Input {
        std::vector<u8> data;
        u64 pts;
        bool end;
    };

    static constexpr size_t Watermark = 24;

    [[nodiscard]] bool Submit(Input input) {
        if (refused) {
            if (refused->pts != input.pts || refused->data != input.data) {
                packets.push_back(std::move(*refused));
            }
            refused.reset();
        }
        if (!input.end && packets.size() >= Watermark) {
            refused = std::move(input);
            return false;
        }
        if (input.end) {
            ++pending_ends;
        }
        packets.push_back(std::move(input));
        return true;
    }

    [[nodiscard]] bool HasRoom() const {
        return pending_ends == 0 && packets.size() < Watermark;
    }

    [[nodiscard]] bool Empty() const {
        return packets.empty();
    }

    [[nodiscard]] size_t Size() const {
        return packets.size();
    }

    Input Pop() {
        auto packet = std::move(packets.front());
        packets.pop_front();
        return packet;
    }

    // Readiness stays off until the decoder has actually delivered the final image.
    void EndDelivered() {
        if (pending_ends > 0) {
            --pending_ends;
        }
    }

    void Clear() {
        packets.clear();
        refused.reset();
        pending_ends = 0;
    }

    // Save states: the queue's contents as plain values, and back.
    [[nodiscard]] const std::deque<Input>& PacketsForSaveState() const {
        return packets;
    }
    [[nodiscard]] const std::optional<Input>& RefusedForSaveState() const {
        return refused;
    }
    [[nodiscard]] size_t PendingEndsForSaveState() const {
        return pending_ends;
    }
    void RestoreForSaveState(std::deque<Input> packets_, std::optional<Input> refused_,
                             size_t pending_ends_) {
        (void)pending_ends_;
        packets = std::move(packets_);
        refused = std::move(refused_);
        // Decoded frames are not saved, so only queued end packets can still be delivered.
        pending_ends = 0;
        for (const auto& in : packets) {
            if (in.end) {
                ++pending_ends;
            }
        }
    }

private:
    std::deque<Input> packets;
    std::optional<Input> refused;
    size_t pending_ends{};
};

} // namespace Service
