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

private:
    std::deque<Input> packets;
    std::optional<Input> refused;
    size_t pending_ends{};
};

}
