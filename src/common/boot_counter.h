// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>

#include "common/common_types.h"

namespace Common {

class BootCounter {
public:
    BootCounter() noexcept {
        next = Head().load(std::memory_order_relaxed);
        while (!Head().compare_exchange_weak(next, this, std::memory_order_release,
                                             std::memory_order_relaxed)) {
        }
    }
    BootCounter(const BootCounter&) = delete;
    BootCounter& operator=(const BootCounter&) = delete;

    u64 Next() noexcept {
        return count.fetch_add(1, std::memory_order_relaxed);
    }
    bool First() noexcept {
        return Next() == 0;
    }
    [[nodiscard]] u64 Count() const noexcept {
        return count.load(std::memory_order_relaxed);
    }

    static void ResetAll() noexcept {
        for (BootCounter* node = Head().load(std::memory_order_acquire); node != nullptr;
             node = node->next) {
            node->count.store(0, std::memory_order_relaxed);
        }
    }

private:
    static std::atomic<BootCounter*>& Head() noexcept {
        static std::atomic<BootCounter*> head{nullptr};
        return head;
    }

    std::atomic<u64> count{0};
    BootCounter* next{nullptr};
};

}
