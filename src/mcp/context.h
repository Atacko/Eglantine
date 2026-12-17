// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <stop_token>
#include <string>

namespace Core {
class System;
}

namespace Mcp {

class ControlLease;
class Host;
class Timeline;

struct ToolContext {
    Core::System* system = nullptr;
    Host* host = nullptr;
    Timeline* timeline = nullptr;
    bool writes_allowed = false;
    ControlLease* control = nullptr;
    std::string session_id;
    const std::atomic<bool>* live_writes = nullptr;
    std::stop_token stop;

    [[nodiscard]] bool GameRunning() const;
};

}
