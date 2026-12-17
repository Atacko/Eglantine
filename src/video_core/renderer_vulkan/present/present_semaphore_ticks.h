// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <vector>

#include "common/common_types.h"

namespace Vulkan {

[[nodiscard]] constexpr bool WaitsForRendererTick(bool renderer_paced, bool has_present_timeline) {
    return renderer_paced || !has_present_timeline;
}

class PresentSemaphoreTicks {
public:
    void Reset(std::size_t count) {
        ticks.assign(count, 0);
    }

    [[nodiscard]] u64 Pending(std::size_t slot) const {
        return ticks[slot];
    }

    [[nodiscard]] u64 Next() const {
        return last + 1;
    }

    void Submitted(std::size_t slot) {
        ticks[slot] = ++last;
    }

private:
    std::vector<u64> ticks;
    u64 last{};
};

}
