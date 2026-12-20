// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <chrono>
#include <mutex>
#include <optional>
#include <string>

namespace Mcp {

class ControlLease {
public:
    using Clock = std::chrono::steady_clock;

    struct Holder {
        std::string session_id;
        std::string label;
        Clock::time_point acquired;
        Clock::time_point expires;
    };

    explicit ControlLease(std::chrono::seconds ttl = std::chrono::seconds{120})
        : default_ttl{ttl} {}

    bool Acquire(const std::string& session, const std::string& label,
                 std::optional<std::chrono::seconds> ttl, Holder& holder);

    bool Touch(const std::string& session, Holder& holder);

    bool Renew(const std::string& session);

    bool Release(const std::string& session);

    void Reset();

    [[nodiscard]] std::optional<Holder> Current();

private:
    void ExpireLocked(Clock::time_point now);

    std::chrono::seconds default_ttl;
    std::chrono::seconds current_ttl{0};
    std::mutex mutex;
    std::optional<Holder> holder;
};

}
