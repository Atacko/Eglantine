// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/net/net.h"

namespace Service::News {

[[nodiscard]] std::string SanitizeMarkdown(std::string_view markdown);
[[nodiscard]] std::vector<Common::Net::Release> ParseNewsReleases(std::string_view body);
[[nodiscard]] std::optional<std::string> FetchNewsReleases();
void StartNewsRefresh(void (*refresh)());

}
