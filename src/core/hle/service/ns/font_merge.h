// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace Service::NS {

std::vector<std::uint8_t> MergeGlyphs(std::span<const std::uint8_t> base,
                                      std::span<const std::uint8_t> donor,
                                      std::span<const std::uint32_t> codepoints);

}
