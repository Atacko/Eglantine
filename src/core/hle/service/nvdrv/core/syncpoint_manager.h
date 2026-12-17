// SPDX-FileCopyrightText: 2022 yuzu Emulator Project
// SPDX-FileCopyrightText: 2022 Skyline Team and Contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <mutex>

#include "common/common_types.h"
#include "core/hle/service/nvdrv/nvdata.h"

namespace Tegra::Host1x {
class Host1x;
}

namespace Service::Nvidia::NvCore {

enum class ChannelType : u32 {
    MsEnc = 0,
    VIC = 1,
    GPU = 2,
    NvDec = 3,
    Display = 4,
    NvJpg = 5,
    TSec = 6,
    Max = 7
};

class SyncpointManager final {
public:
    explicit SyncpointManager(Tegra::Host1x::Host1x& host1x);
    ~SyncpointManager();

    bool IsSyncpointAllocated(u32 id) const;

    u32 AllocateSyncpoint(bool client_managed);

    bool HasSyncpointExpired(u32 id, u32 threshold) const;

    bool IsFenceSignalled(NvFence fence) const {
        return HasSyncpointExpired(fence.id, fence.value);
    }

    u32 IncrementSyncpointMaxExt(u32 id, u32 amount);

    u32 ReadSyncpointMinValue(u32 id);

    u32 UpdateMin(u32 id);

    void FreeSyncpoint(u32 id);

    NvFence GetSyncpointFence(u32 id);

    struct SavedSyncpoint {
        u32 counter_min;
        u32 counter_max;
        u8 interface_managed;
        u8 reserved;
        u8 pad[2];
    };
    static constexpr std::size_t NumSyncpoints = 192;
    std::array<SavedSyncpoint, NumSyncpoints> CaptureTable();
    void RestoreTable(const std::array<SavedSyncpoint, NumSyncpoints>& table);

    static constexpr std::array<u32, static_cast<u32>(ChannelType::Max)> channel_syncpoints{
        0x0,
        0xC,
        0x0,
        0x36,
        0x0,
        0x37,
        0x0,
    };        //!< Maps each channel ID to a constant syncpoint

private:
    u32 ReserveSyncpoint(u32 id, bool client_managed);

    u32 FindFreeSyncpoint();

    struct SyncpointInfo {
        std::atomic<u32> counter_min; //!< The least value the syncpoint can be (The value it was
                                      //!< when it was last synchronized with host1x)
        std::atomic<u32> counter_max; //!< The maximum value the syncpoint can reach according to
                                      //!< the current usage
        bool interface_managed; //!< If the syncpoint is managed by a host1x client interface, a
                                //!< client interface is a HW block that can handle host1x
                                //!< transactions on behalf of a host1x client (Which would
                                //!< otherwise need to be manually synced using PIO which is
                                //!< synchronous and requires direct cooperation of the CPU)
        bool reserved; //!< If the syncpoint is reserved or not, not to be confused with a reserved
                       //!< value
    };

    static constexpr std::size_t SyncpointCount{NumSyncpoints};
    std::array<SyncpointInfo, SyncpointCount> syncpoints{};
    std::mutex reservation_lock;

    Tegra::Host1x::Host1x& host1x;
};

}
