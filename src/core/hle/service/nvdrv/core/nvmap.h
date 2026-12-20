// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: 2022 yuzu Emulator Project
// SPDX-FileCopyrightText: 2022 Skyline Team and Contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include "common/container/unordered_map.h"
#include <assert.h>

#include "common/bit_field.h"
#include "common/common_types.h"
#include "core/hle/service/nvdrv/core/container.h"
#include "core/hle/service/nvdrv/nvdata.h"

namespace Tegra {

namespace Host1x {
class Host1x;
}

}

namespace Service::Nvidia::NvCore {

class Container;
class NvMap {
public:
    struct Handle {
        std::mutex mutex;

        u64 align{};
        u64 size;
        u64 aligned_size;
        u64 orig_size;

        s32 dupes{1};
        s32 internal_dupes{0};

        using Id = u32;
        Id id;

        s64 pins{};
        u32 pin_virt_address{};
        std::optional<typename std::list<std::shared_ptr<Handle>>::iterator> unmap_queue_entry{};

        union Flags {
            u32 raw;
            BitField<0, 1, u32> map_uncached;
            BitField<2, 1, u32> keep_uncached_after_free;
            BitField<4, 1, u32> _unk0_;
        } flags{};
        static_assert(sizeof(Flags) == sizeof(u32));

        VAddr address{};
        bool is_shared_mem_mapped{};

        u8 kind{};
        bool allocated{};
        bool in_heap{};
        NvCore::SessionId session_id{};

        DAddr d_address{};

        Handle(u64 size, Id id);

        [[nodiscard]] NvResult Alloc(Flags pFlags, u32 pAlign, u8 pKind, u64 pAddress,
                                     NvCore::SessionId pSessionId);

        [[nodiscard]] NvResult Duplicate(bool internal_session);

        u8* GetPointer() {
            if (!address) {
                return nullptr;
            }

            is_shared_mem_mapped = true;
            return reinterpret_cast<u8*>(address);
        }
    };

    struct FreeInfo {
        u64 address;
        u64 size;
        bool was_uncached;
        bool can_unlock;
    };

    explicit NvMap(Container& core, Tegra::Host1x::Host1x& host1x);

    [[nodiscard]] NvResult CreateHandle(u64 size, std::shared_ptr<NvMap::Handle>& result_out);

    std::shared_ptr<Handle> GetHandle(Handle::Id handle);

    DAddr GetHandleAddress(Handle::Id handle);

    DAddr PinHandle(Handle::Id handle, bool low_area_pin);

    void UnpinHandle(Handle::Id handle);

    void DuplicateHandle(Handle::Id handle, bool internal_session = false);

    std::optional<FreeInfo> FreeHandle(Handle::Id handle, bool internal_session);

    void UnmapAllHandles(NvCore::SessionId session_id);

    [[nodiscard]] u32 GetNextHandleIdForSaveState() const {
        return next_handle_id.load(std::memory_order_relaxed);
    }
    void SetNextHandleIdForSaveState(u32 id) {
        next_handle_id.store(id, std::memory_order_relaxed);
    }

private:
    std::list<std::shared_ptr<Handle>> unmap_queue{};
    std::mutex unmap_queue_lock{};

    ::Common::unordered_map<Handle::Id, std::shared_ptr<Handle>>
        handles{};
    std::mutex handles_lock;

    static constexpr u32 HandleIdIncrement{
        4};
    std::atomic<u32> next_handle_id{HandleIdIncrement};
    Tegra::Host1x::Host1x& host1x;

    void AddHandle(std::shared_ptr<Handle> handle);

    void UnmapHandle(Handle& handle_description);

    bool TryRemoveHandle(const Handle& handle_description);

    Container& core;
};
}
