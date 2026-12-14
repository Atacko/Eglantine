// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <memory>
#include <new>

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

// The library can dispatch through a host-provided table. NVN calls frequently alternate
// between the application, the SDK and their thunks. Cache positive entries from all three
// while leaving code outside the configured span to the ordinary module lookup.
class ScarletNxSharedDispatch {
public:
    using GuestFn = ScarletNxDispatchCache::GuestFn;

    // Called under the process lock. The table never moves once visible to a CPU.
    bool Initialize(u64 begin, u64 end) {
        constexpr u64 MaxCodeBytes = 128ULL << 20;
        if (m_slots) {
            return true;
        }
        if (begin >= end || ((begin | end) & 3) != 0 || end - begin > MaxCodeBytes) {
            return false;
        }
        m_slots.reset(new (std::nothrow) GuestFn[(end - begin) / 4]{});
        if (!m_slots) {
            return false;
        }
        m_begin = begin;
        m_end = end;
        return true;
    }

    [[nodiscard]] bool Initialized() const {
        return m_slots != nullptr;
    }

    [[nodiscard]] bool Contains(u64 pc) const {
        return pc - m_begin < m_end - m_begin && (pc & 3) == 0;
    }

    void Bind(CPU& cpu) const;

    /// Seed every valid leader in one pass, keeping the earliest module on overlap.
    void PublishModule(const snx_recompiled* module);

    // Only the process writes slots, serialized with code invalidation. Generated code reads
    // the function pointers atomically using the same ABI as a recompiler-owned table.
    void Publish(u64 pc, GuestFn fn) {
        static_assert(std::atomic_ref<GuestFn>::is_always_lock_free);
        if (fn && Contains(pc)) {
            std::atomic_ref{m_slots[(pc - m_begin) / 4]}.store(fn, std::memory_order_release);
        }
    }

    void ClearWindow(u64 begin, u64 end) {
        if (begin >= m_end || end <= m_begin) {
            return;
        }
        u64 index = begin > m_begin ? (begin - m_begin) / 4 : 0;
        const u64 limit = ((end < m_end ? end : m_end) - m_begin) / 4;
        for (; index < limit; ++index) {
            std::atomic_ref{m_slots[index]}.store(nullptr, std::memory_order_release);
        }
    }

private:
    std::unique_ptr<GuestFn[]> m_slots;
    u64 m_begin{};
    u64 m_end{};
};

} // namespace Core
