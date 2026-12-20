// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/common_types.h"
#include "core/hle/service/nvdrv/nvdata.h"

namespace Service::Nvidia {

enum class JournalDevice : u8 {
    Other,
    Nvmap,
    AsGpu,
    Gpu,
    CtrlGpu,
    Ctrl,
    Stub,
};

class IoctlJournal {
public:
    struct Entry {
        s32 fd{};
        u32 command{};
        u8 kind{};
        u8 device{};
        u8 compare_output{};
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

    [[nodiscard]] bool Snapshot(std::vector<Entry>& out, std::string& error) const;

    [[nodiscard]] bool Empty() const;

    [[nodiscard]] static bool IsRecordable(JournalDevice device, Ioctl command, u8 kind);

private:
    enum class Op : u8 {
        Stateless,
        Setting,
        Keep,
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

    using SeqKey = std::pair<u64, u32>;

    [[nodiscard]] static Op Classify(JournalDevice device, Ioctl command, u8 kind);

    SeqKey Add(Entry&& entry);
    void AddAt(SeqKey key, Entry&& entry);
    void Erase(SeqKey seq);
    void TrackMapping(SeqKey seq, u32 handle);
    void UntrackMapping(SeqKey seq);
    void SetTaint(std::string reason);
    void InvalidateLocked(const char* reason) noexcept;
    void RecordLocked(DeviceFD fd, JournalDevice device, Ioctl command, u8 kind, Op op,
                      std::span<const u8> input, std::span<const u8> inline_input,
                      std::span<const u8> output, size_t inline_output_size, NvResult result);
    void OnCloseLocked(DeviceFD fd, JournalDevice device);
    [[nodiscard]] bool DropRemapsUnder(s32 fd, u64 offset, u64 size);
    [[nodiscard]] bool TrimRemapRange(s32 fd, u32 start_page, u64 end_page);
    void TrimRemapsUnder(s32 fd, u64 offset, u64 size);
    [[nodiscard]] u64 NvmapHandleSize(u32 handle) const;

    struct NvmapObject {
        s32 references{};
        std::vector<SeqKey> entries;
        std::vector<SeqKey> from_ids;
        std::set<SeqKey> live_mappings;
    };
    struct AsMapRemap {
        s64 buffer_offset{};
        u64 size{};
        SeqKey seq{};
    };
    struct AsMapping {
        SeqKey map{};
        u64 size{};
        std::vector<AsMapRemap> remaps;
    };
    struct AsRemapEntry {
        u32 big_pages{};
        SeqKey seq{};
    };

    mutable std::mutex mutex;
    u64 next_seq{1};
    std::map<SeqKey, Entry> live;
    std::map<std::pair<s32, u32>, SeqKey> settings;
    std::map<s32, u32> as_big_page_sizes;
    std::map<std::pair<s32, u64>, SeqKey> as_spaces;
    std::map<std::pair<s32, u64>, AsMapping> as_maps;
    std::map<std::pair<s32, u32>, AsRemapEntry> as_remaps;
    std::map<u32, NvmapObject> nvmap_handles;
    std::map<SeqKey, u32> mapping_handles;
    std::atomic<bool> tainted{false};
    const char* taint_reason{nullptr};
    std::string taint;
};

}
