// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <chrono>

#include "common/common_types.h"
#include "common/game_ids.h"
#include "core/file_sys/common_funcs.h"

namespace Service::FileSystem {

// The Switch 1 card delay can starve a movie client that reads its next packet
// and releases decoder images on the same thread. See Lichii #659 and #1500.
// Age of Imprisonment needs paced reads even with a warm host cache (#2005).
struct StorageReadTiming {
    s64 megabytes_per_second{};
    bool charge_full_read{};

    static constexpr StorageReadTiming For(bool switch2, u64 program_id, s64 override_mbps = -1) {
        if (override_mbps >= 0) {
            return {override_mbps, false};
        }
        if (!switch2) {
            return {40, false};
        }
        if (FileSys::GetBaseTitleID(program_id) == Common::GameIds::HyruleWarriorsProgramId) {
            return {100, true};
        }
        return {};
    }

    [[nodiscard]] constexpr std::chrono::nanoseconds Delay(s64 bytes) const {
        if (megabytes_per_second <= 0 || bytes <= 0) {
            return {};
        }
        // An IPC transfer cannot exceed the size of a guest address space.
        constexpr s64 max_transfer = s64{1} << 39;
        const s64 charge = (std::min)(bytes, charge_full_read ? max_transfer : s64{65536});
        return std::chrono::nanoseconds{charge * 1000 / megabytes_per_second};
    }
};

} // namespace Service::FileSystem
