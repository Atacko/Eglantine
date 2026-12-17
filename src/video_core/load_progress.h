// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <mutex>
#include <utility>

#include "video_core/rasterizer_interface.h"

namespace VideoCore {

class LoadProgressSink {
public:
    void Set(DiskResourceLoadCallback callback) {
        std::scoped_lock lock{mutex};
        target = std::move(callback);
    }

    void Clear() {
        std::scoped_lock lock{mutex};
        target = nullptr;
    }

    void Report(LoadCallbackStage stage, std::size_t value, std::size_t total) const {
        std::scoped_lock lock{mutex};
        if (target) {
            target(stage, value, total);
        }
    }

private:
    mutable std::mutex mutex;
    DiskResourceLoadCallback target;
};

}
