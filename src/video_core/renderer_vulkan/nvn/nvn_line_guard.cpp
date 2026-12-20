// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <bit>
#include <cassert>

#include "video_core/renderer_vulkan/nvn/nvn_line_guard.h"

namespace Vulkan::Nvn {

MirrorLineGuard::Token::Token(std::shared_ptr<MirrorLineGuard> guard_) : guard{std::move(guard_)} {}

MirrorLineGuard::Token::~Token() {
    guard->Release(*this);
}

MirrorLineGuard::MirrorLineGuard(u64 pool_size, std::shared_ptr<LineGuardStats> stats_,
                                 std::thread::id replay_thread_,
                                 std::chrono::milliseconds wait_limit_)
    : pages{(pool_size + PAGE - 1) / PAGE}, stats{std::move(stats_)}, replay_thread{replay_thread_},
      wait_limit{wait_limit_}, hot((pages + 63) / 64), armed(hot.size()), ready(hot.size()) {}

bool MirrorLineGuard::InFlight(u64 first, u64 last) const {
    return std::ranges::any_of(live, [&](const Token* token) {
        return std::ranges::any_of(token->pages, [&](const std::pair<u64, u64>& run) {
            return run.first <= last && first <= run.second;
        });
    });
}

void MirrorLineGuard::Release(const Token& token) {
    {
        std::scoped_lock lock{mutex};
        for (const auto& [first, last] : token.observing) {
            for (u64 page = first; page <= last;) {
                const u64 end = (std::min)(last, page | u64{63});
                const u64 word = page / 64;
                const u64 mask = (~u64{0} << (page % 64)) & (~u64{0} >> (63 - end % 64));
                ready[word] |= armed[word] & mask;
                page = end + 1;
            }
        }
        if (token.pages.empty()) {
            return;
        }
        std::erase(live, &token);
    }
    idle.notify_all();
}

MirrorLineGuard::Recording MirrorLineGuard::Record(u64 begin, u64 end, bool lines) {
    Recording recording;
    RecordInto(recording, begin, end, lines);
    return recording;
}

void MirrorLineGuard::RecordInto(Recording& recording, u64 begin, u64 end, bool lines) {
    assert(!recording.token || recording.token->guard.get() == this);
    recording.runs.clear();
    recording.arm.clear();
    recording.disarm_all = false;
    end = (std::min)(end, pages * PAGE);
    if (begin >= end) {
        return;
    }
    std::scoped_lock lock{mutex};
    if (disarm_pending && live.empty()) {
        disarm_pending = false;
        recording.disarm_all = true;
    }
    if (!lines || exact_only) {
        recording.runs.push_back({begin, end, false});
        stats->exact_bytes.fetch_add(end - begin, std::memory_order_relaxed);
        return;
    }
    const auto append = [](auto& ranges, u64 first, u64 last) {
        if (!ranges.empty() && ranges.back().second + 1 == first) {
            ranges.back().second = last;
        } else {
            ranges.emplace_back(first, last);
        }
    };
    const auto token = [&]() -> Token& {
        if (!recording.token) {
            recording.token = std::make_shared<Token>(shared_from_this());
        }
        return *recording.token;
    };
    u64 line_bytes = 0;
    u64 armed_now = 0;
    const u64 last_page = (end - 1) / PAGE;
    for (u64 page = begin / PAGE; page <= last_page;) {
        const u64 last = (std::min)(last_page, page | u64{63});
        const u64 word = page / 64;
        const u64 bits = ready[word] >> (page % 64);
        const bool line = (bits & 1) != 0;
        const u64 run = line ? std::countr_one(bits) : std::countr_zero(bits);
        const u64 next = (std::min)(page + run, last + 1);
        const u64 from = (std::max)(begin, page * PAGE);
        const u64 to = (std::min)(end, next * PAGE);
        if (recording.runs.empty() || recording.runs.back().lines != line) {
            recording.runs.push_back({from, to, line});
        } else {
            recording.runs.back().end = to;
        }
        if (line) {
            auto& active = token();
            if (active.pages.empty()) {
                live.push_back(&active);
            }
            append(active.pages, page, next - 1);
            line_bytes += to - from;
        } else {
            const u64 mask = (~u64{0} << (page % 64)) & (~u64{0} >> (63 - (next - 1) % 64));
            u64 to_arm = mask & ~(armed[word] | hot[word]);
            armed_now += std::popcount(to_arm);
            while (to_arm != 0) {
                const u64 first = std::countr_zero(to_arm);
                const u64 count = std::countr_one(to_arm >> first);
                const u64 first_page = word * 64 + first;
                const u64 last_page_in_run = first_page + count - 1;
                append(recording.arm, first_page, last_page_in_run);
                append(token().observing, first_page, last_page_in_run);
                const u64 run_mask = (~u64{0} << first) & (~u64{0} >> (64 - first - count));
                armed[word] |= run_mask;
                to_arm &= ~run_mask;
            }
        }
        page = next;
    }
    if (armed_now) {
        stats->armed_pages.fetch_add(armed_now, std::memory_order_relaxed);
    }
    if (line_bytes) {
        stats->line_bytes.fetch_add(line_bytes, std::memory_order_relaxed);
    }
    if (line_bytes < end - begin) {
        stats->exact_bytes.fetch_add(end - begin - line_bytes, std::memory_order_relaxed);
    }
}

bool MirrorLineGuard::Touched(u64 begin, u64 end) {
    if (end <= begin || pages == 0 || begin >= pages * PAGE) {
        return true;
    }
    const u64 first = begin / PAGE;
    const u64 last = (std::min)((end - 1) / PAGE, pages - 1);
    std::unique_lock lock{mutex};
    for (u64 page = first; page <= last; ++page) {
        if (!Bit(hot, page)) {
            SetBit(hot, page);
            ClearBit(armed, page);
            ClearBit(ready, page);
            ++hot_pages;
            stats->hot_pages.fetch_add(1, std::memory_order_relaxed);
        }
    }
    if (!exact_only && hot_pages > MAX_HOT_PAGES) {
        exact_only = true;
        disarm_pending = true;
        stats->exact_pools.fetch_add(1, std::memory_order_relaxed);
    }
    if (std::this_thread::get_id() == replay_thread) {
        return true;
    }
    const auto start = std::chrono::steady_clock::now();
    bool waited = false;
    const bool done = idle.wait_for(lock, wait_limit, [&] {
        if (InFlight(first, last)) {
            waited = true;
            return false;
        }
        return true;
    });
    if (waited) {
        stats->waits.fetch_add(1, std::memory_order_relaxed);
        stats->wait_us.fetch_add(
            static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(
                                 std::chrono::steady_clock::now() - start)
                                 .count()),
            std::memory_order_relaxed);
    }
    if (!done) {
        stats->timeouts.fetch_add(1, std::memory_order_relaxed);
        if (!exact_only) {
            exact_only = true;
            disarm_pending = true;
            stats->exact_pools.fetch_add(1, std::memory_order_relaxed);
        }
    }
    return done;
}

bool MirrorLineGuard::ExactOnly() const {
    std::scoped_lock lock{mutex};
    return exact_only;
}

u32 MirrorLineGuard::HotPages() const {
    std::scoped_lock lock{mutex};
    return hot_pages;
}

bool MirrorLineGuard::HotPage(u64 page) const {
    std::scoped_lock lock{mutex};
    return page < pages && Bit(hot, page);
}

}
