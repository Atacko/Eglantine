// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <cstddef>
#include <memory>

#include "common/common_types.h"

struct CPU;
struct snx_recompiled;

namespace Core {

class ScarletNxDispatchCache {
public:
    using GuestFn = void (*)(CPU*, u64);

    struct Function {
        snx_recompiled* module{};
        GuestFn entry{};
        bool failed{};
    };

    static constexpr bool IsStable(u64 generation) {
        return (generation & 1) == 0;
    }

    // NVN thunks and the guest's many render call sites are often aligned alike.
    // Give them a wider index once the process starts using HLE graphics.
    void EnableNvnCache() {
        if (!m_nvn_entries) {
            m_nvn_entries = std::make_unique<Entry[]>(1U << NvnIndexBits);
        }
    }

    [[nodiscard]] bool HasNvnCache() const {
        return m_nvn_entries != nullptr;
    }

    template <typename ReadGeneration, typename ReadSlot, typename FindLocked>
    Function Lookup(u64 pc, ReadGeneration read_generation, ReadSlot read_slot,
                    FindLocked find_locked) {
        auto& cached = m_nvn_entries
                           ? m_nvn_entries[(pc * 0x9e3779b97f4a7c15ULL) >> (64 - NvnIndexBits)]
                           : m_entries[(pc >> 2) & (EntryCount - 1)];
        if (cached.module && cached.pc == pc) {
            const auto generation = read_generation();
            if (IsStable(generation) && generation == cached.generation) {
                // Retired modules remain mapped, but a dispatch slot can be concurrently cleared.
                const auto entry = read_slot(cached.module, pc);
                if (entry && read_generation() == generation) {
                    return {cached.module, entry, false};
                }
            }
        }
        u64 generation{};
        const auto function = find_locked(pc, generation);
        if (function.entry && IsStable(generation)) {
            cached = {pc, generation, function.module};
        }
        return function;
    }

private:
    static constexpr std::size_t EntryCount = 256;

    struct Entry {
        u64 pc{};
        u64 generation{};
        snx_recompiled* module{};
    };
    static constexpr unsigned NvnIndexBits = 14;
    std::array<Entry, EntryCount> m_entries{};
    std::unique_ptr<Entry[]> m_nvn_entries;
};

} // namespace Core
