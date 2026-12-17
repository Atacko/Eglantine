// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string_view>
#include <vector>

#include "common/common_types.h"

namespace Common::FrameCapture {

[[nodiscard]] std::vector<u64> ParseList(std::string_view text);

[[nodiscard]] bool Listed(u64 present);

[[nodiscard]] bool Periodic();

}
