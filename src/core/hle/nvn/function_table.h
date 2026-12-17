// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <span>
#include <string_view>

namespace Core::NvnHle {

[[nodiscard]] std::span<const std::string_view> FunctionNames();

}
