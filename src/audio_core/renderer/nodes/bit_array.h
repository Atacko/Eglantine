// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <vector>

#include "common/common_types.h"

namespace AudioCore::Renderer {
struct BitArray {
    void reset() {
        buffer.assign(buffer.size(), false);
    }

    std::vector<bool> buffer{};
    u32 size{};
};

}
