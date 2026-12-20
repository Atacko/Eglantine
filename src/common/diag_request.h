// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "common/common_types.h"

namespace Common::DiagRequest {

struct Batch;

struct Request {
    std::string command;
    std::vector<std::string> args;
    Batch* batch{};

    [[nodiscard]] const std::filesystem::path& Directory() const;
    [[nodiscard]] u32 NumberArg(size_t index, u32 fallback) const;
};

using Handler = std::function<void(const Request&)>;

void Register(std::string command, Handler handler);

void RegisterUnavailable(std::string command, std::string reason);

[[nodiscard]] bool TrySwitchEnabled(std::string_view name);
[[nodiscard]] bool TrySwitchEnabled(std::string_view name, bool recommended_value);
[[nodiscard]] bool SetTrySwitch(std::string_view name, bool enabled);
[[nodiscard]] u64 TrySwitchGeneration();
[[nodiscard]] bool TrySwitchDiffersFromDefault(std::string_view name);

namespace Detail {
extern std::atomic<s64> g_next_poll_ns;
void PollSlow(s64 now_ns);
}

inline void Poll(std::chrono::steady_clock::time_point now) {
    const s64 now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
    if (now_ns < Detail::g_next_poll_ns.load(std::memory_order_relaxed)) {
        return;
    }
    Detail::PollSlow(now_ns);
}

class Budget {
public:
    void Arm(u32 count, std::filesystem::path directory);
    [[nodiscard]] bool Active() const noexcept {
        return remaining.load(std::memory_order_relaxed) != 0;
    }
    bool Claim(std::filesystem::path& directory, u32* ordinal = nullptr);
    [[nodiscard]] u32 Remaining() const noexcept {
        return remaining.load(std::memory_order_relaxed);
    }
    [[nodiscard]] u32 Epoch() const noexcept {
        return epoch.load(std::memory_order_relaxed);
    }
    [[nodiscard]] std::filesystem::path Directory() const;

private:
    std::atomic<u32> remaining{0};
    std::atomic<u32> epoch{0};
    u32 claimed{};
    mutable std::mutex mutex;
    std::filesystem::path directory;
};

Budget& TextureBudget();
Budget& FrameBudget();

void SetUserDirectoryForTesting(std::filesystem::path directory);

}
