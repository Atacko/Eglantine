// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "common/common_types.h"
#include "common/container/unordered_map.h"

namespace Core::LaunchTimestampCache {

using CacheMap = Common::unordered_map<u64, s64>;
using CountMap = Common::unordered_map<u64, u64>;

void ParseCache(std::string_view data, CacheMap& timestamps, CountMap& counts);
[[nodiscard]] std::optional<std::string> SerializeCache(const CacheMap& timestamps,
                                                        const CountMap& counts);

}
