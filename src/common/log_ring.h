// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "common/common_types.h"

namespace Common::Log {

struct RingLine {
    u64 sequence;
    std::string text;
};

void SetRingCapacity(std::size_t capacity);

[[nodiscard]] std::size_t RingCapacity();

[[nodiscard]] u64 RingNewestSequence();

[[nodiscard]] std::vector<RingLine> ReadRing(u64 after);

}
