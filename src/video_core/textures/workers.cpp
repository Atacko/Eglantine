// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cstdlib>

#include "video_core/textures/workers.h"

namespace Tegra::Texture {

Common::ThreadWorker& GetThreadWorkers() {
    static Common::ThreadWorker workers{[] {
        if (const char* text = std::getenv("EDEN_NX2_TRANSCODE_THREADS")) {
            return (std::max)(static_cast<u32>(std::strtoul(text, nullptr, 10)), 1U);
        }
        return (std::max)(std::thread::hardware_concurrency() / 4, 2U);
    }(), "ImageTranscode", {}, Common::ThreadPlacement::Efficiency};
    return workers;
}

}
