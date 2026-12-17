// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#include "video_core/upscaler.h"

namespace VideoCore::Upscaler {

Settings::Upscaler Effective() {
    return Settings::Upscaler::Auto;
}

void ResetSession() noexcept {}

}
