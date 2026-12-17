// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <optional>

#include "dynarmic/interface/A32/a32.h"
#include "dynarmic/interface/A64/a64.h"

namespace Dynarmic {

[[nodiscard]] bool TryCreateJit(const A32::UserConfig& config, std::optional<A32::Jit>& output);
[[nodiscard]] bool TryCreateJit(const A64::UserConfig& config, std::optional<A64::Jit>& output);

}
