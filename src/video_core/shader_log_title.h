// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "common/settings.h"
#include "video_core/shader_log.h"

namespace VideoCommon::ShaderLog {

inline void UpdateTitle() {
    if (!Enabled() || TitleKnown()) {
        return;
    }
    const u64 title_id = Settings::GetCurrentProgramID();
    if (title_id == 0) {
        return;
    }
    SetTitle(title_id, {});
}

}
