// SPDX-FileCopyrightText: Copyright 2019 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>
#include "common/common_types.h"

namespace Core::Timing {
class CoreTiming;
struct EventType;
}

namespace Core::Memory {
class Memory;
}

namespace Tools {

class Freezer {
public:
    struct Entry {
        VAddr address;
        u32 width;
        u64 value;
    };

    explicit Freezer(Core::Timing::CoreTiming& core_timing_, Core::Memory::Memory& memory_);
    ~Freezer();

    void SetActive(bool is_active);

    bool IsActive() const;

    void Clear();

    u64 Freeze(VAddr address, u32 width);

    void Unfreeze(VAddr address);

    bool IsFrozen(VAddr address) const;

    void SetFrozenValue(VAddr address, u64 value);

    std::optional<Entry> GetEntry(VAddr address) const;

    std::vector<Entry> GetEntries() const;

private:
    using Entries = std::vector<Entry>;

    Entries::iterator FindEntry(VAddr address);
    Entries::const_iterator FindEntry(VAddr address) const;

    void FrameCallback(std::chrono::nanoseconds ns_late);
    void FillEntryReads();

    std::atomic_bool active{false};

    mutable std::mutex entries_mutex;
    Entries entries;

    std::shared_ptr<Core::Timing::EventType> event;
    Core::Timing::CoreTiming& core_timing;
    Core::Memory::Memory& memory;
};

}
