// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <filesystem>
#include <span>
#include <string>
#include <string_view>

#include "common/common_types.h"

namespace Common::DiagRequest {

bool WritePng(const std::filesystem::path& path, u32 width, u32 height, std::span<const u8> rgba);

bool WriteTextFile(const std::filesystem::path& path, std::string_view text);

[[nodiscard]] std::string JsonEscape(std::string_view text);

}
