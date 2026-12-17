// SPDX-FileCopyrightText: Copyright 2020 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <chrono>
#include <string>

namespace Common::TimeZone {

[[nodiscard]] const std::array<const char*, 46>& GetTimeZoneStrings();

[[nodiscard]] std::string GetDefaultTimeZone();

[[nodiscard]] std::chrono::seconds GetCurrentOffsetSeconds();

[[nodiscard]] std::string FindSystemTimeZone();

}
