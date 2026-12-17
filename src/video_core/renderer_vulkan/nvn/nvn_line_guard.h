// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "common/common_types.h"

namespace Vulkan::Nvn {

struct LineGuardStats {
    std::atomic<u64> line_bytes{};
    std::atomic<u64> exact_bytes{};
    std::atomic<u64> armed_pages{};
    std::atomic<u64> hot_pages{};
    std::atomic<u64> waits{};
    std::atomic<u64> wait_us{};
    std::atomic<u64> timeouts{};
    std::atomic<u64> exact_pools{};
};

class MirrorLineGuard : public std::enable_shared_from_this<MirrorLineGuard> {
public:
    static constexpr u64 PAGE = 4096;
    static constexpr u32 MAX_HOT_PAGES = 16;
    static constexpr std::chrono::milliseconds DEFAULT_WAIT_LIMIT{250};

    struct Run {
        u64 begin{};
        u64 end{};
        bool lines{};
        friend bool operator==(const Run&, const Run&) = default;
    };

    class Token {
    public:
        explicit Token(std::shared_ptr<MirrorLineGuard> guard_);
        ~Token();
        Token(const Token&) = delete;
        Token& operator=(const Token&) = delete;

    private:
        friend class MirrorLineGuard;
        std::shared_ptr<MirrorLineGuard> guard;
        std::vector<std::pair<u64, u64>> pages;
        std::vector<std::pair<u64, u64>> observing;
    };

    struct Recording {
        std::vector<Run> runs;
        std::vector<std::pair<u64, u64>> arm;
        std::shared_ptr<Token> token;
        bool disarm_all{false};
    };

    MirrorLineGuard(u64 pool_size, std::shared_ptr<LineGuardStats> stats_,
                    std::thread::id replay_thread_ = {},
                    std::chrono::milliseconds wait_limit_ = DEFAULT_WAIT_LIMIT);

    Recording Record(u64 begin, u64 end, bool lines = true);

    void RecordInto(Recording& recording, u64 begin, u64 end, bool lines = true);

    bool Touched(u64 begin, u64 end);

    [[nodiscard]] bool ExactOnly() const;
    [[nodiscard]] u32 HotPages() const;
    [[nodiscard]] bool HotPage(u64 page) const;

private:
    [[nodiscard]] bool Bit(const std::vector<u64>& bits, u64 page) const {
        return ((bits[page / 64] >> (page % 64)) & 1) != 0;
    }
    void SetBit(std::vector<u64>& bits, u64 page) {
        bits[page / 64] |= u64{1} << (page % 64);
    }
    void ClearBit(std::vector<u64>& bits, u64 page) {
        bits[page / 64] &= ~(u64{1} << (page % 64));
    }
    [[nodiscard]] bool InFlight(u64 first, u64 last) const;
    void Release(const Token& token);

    const u64 pages;
    const std::shared_ptr<LineGuardStats> stats;
    const std::thread::id replay_thread;
    const std::chrono::milliseconds wait_limit;
    mutable std::mutex mutex;
    std::condition_variable idle;
    std::vector<u64> hot;
    std::vector<u64> armed;
    std::vector<u64> ready;
    u32 hot_pages{0};
    bool exact_only{false};
    bool disarm_pending{false};
    std::vector<const Token*> live;
};

}
