// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string>

namespace Common {

void ConfigureDriverShaderCache(bool enabled, unsigned size_gib);

void CreateDriverShaderCacheFolder();

[[nodiscard]] std::string DriverShaderCacheDescription();

}
