// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <map>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/common_types.h"
#include "core/hle/service/nvdrv/nvdata.h"

namespace Service::Nvidia {

/// Device kinds the journal tells apart (by the name the fd was opened with).
enum class JournalDevice : u8 {
    Other,
    Nvmap,
    AsGpu,
    Gpu,
    CtrlGpu,
    Ctrl,
    Stub, ///< Switch 2 node served by nx2_stub_device: every ioctl is stateless
};

/**
 * Save states: the ioctls that built the live nvdrv device state, per fd, in creation order.
 *
 * Only ioctls that leave state behind are kept, and the journal is compacted as it is written:
 * an unmap drops its map, a free that ends a handle drops everything about it, a setting keeps
 * only its last value, and closing an fd drops its entries. So its size follows the live objects,
 * not play time. Replaying the entries through the real handlers on a fresh boot rebuilds the
 * host-side objects (GPU address spaces, channels, nvmap handles).
 *
 * An ioctl the journal can't replay taints it: a save is refused from then on.
 */
class IoctlJournal {
public:
    struct Entry {
        s32 fd{};
        u32 command{};
        u8 kind{}; ///< 1, 2 or 3: the Ioctl variant
        u8 device{};
        u8 compare_output{}; ///< Replay must give the same output (handles, offsets)
        u8 reserved{};
        u32 inline_output_size{};
        std::vector<u8> input;
        std::vector<u8> inline_input;
        std::vector<u8> output;
    };

    static constexpr size_t MaxEntries = 1u << 16;
    static constexpr u32 MaxInlineOutputSize = 64u << 10;

    [[nodiscard]] static JournalDevice DeviceFor(std::string_view name);

    void Record(DeviceFD fd, JournalDevice device, Ioctl command, u8 kind,
                std::span<const u8> input, std::span<const u8> inline_input,
                std::span<const u8> output, size_t inline_output_size, NvResult result);
    void OnClose(DeviceFD fd, JournalDevice device);

    /// The live entries in creation order. False (with `error`) when the journal is tainted.
    [[nodiscard]] bool Snapshot(std::vector<Entry>& out, std::string& error) const;

    /// A fresh boot replays into an empty journal; the replayed ioctls rebuild it.
    [[nodiscard]] bool Empty() const;

private:
    enum class Op : u8 {
        Stateless,
        Setting, ///< Last value per (fd, command) wins
        Keep,    ///< Kept until the fd closes
        NvmapCreate,
        NvmapFromId,
        NvmapAlloc,
        NvmapFree,
        AsAllocAs,
        AsAllocSpace,
        AsFreeSpace,
        AsMap,
        AsUnmap,
        AsRemap,
        Taint,
    };

    [[nodiscard]] static Op Classify(JournalDevice device, Ioctl command, u8 kind);

    u64 Add(Entry&& entry);
    void Erase(u64 seq);
    void SetTaint(std::string reason);

    struct NvmapObject {
        s32 references{};
        std::vector<u64> entries;  ///< Create, Alloc
        std::vector<u64> from_ids; ///< FromId entries not yet matched by a Free
    };
    struct AsMapRemap {
        s64 buffer_offset{};
        u64 size{};
        u64 seq{};
    };
    struct AsMapping {
        u64 map{};
        std::vector<AsMapRemap> remaps; ///< MapBufferEx entries with the remap flag on it
    };
    struct AsRemapEntry {
        u32 big_pages{};
        u64 seq{};
    };

    mutable std::mutex mutex;
    u64 next_seq{1};
    std::map<u64, Entry> live;
    std::map<std::pair<s32, u32>, u64> settings;
    std::map<s32, u32> as_big_page_sizes;              ///< fd -> vm.big_page_size
    std::map<std::pair<s32, u64>, u64> as_spaces;      ///< (fd, offset) -> AllocSpace entry
    std::map<std::pair<s32, u64>, AsMapping> as_maps;  ///< (fd, offset)
    std::map<std::pair<s32, u32>, AsRemapEntry> as_remaps; ///< (fd, as_offset_big_pages)
    std::map<u32, NvmapObject> nvmap_handles;
    std::string taint;
};

} // namespace Service::Nvidia
