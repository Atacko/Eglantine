// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <cstring>
#include <iterator>
#include <limits>
#include <utility>
#include <vector>

#include <fmt/format.h>

#include "common/logging.h"
#include "core/hle/service/nvdrv/ioctl_journal.h"

namespace Service::Nvidia {
namespace {

template <typename T>
T ReadAt(std::span<const u8> bytes, size_t offset) {
    T value{};
    if (offset + sizeof(T) <= bytes.size()) {
        std::memcpy(&value, bytes.data() + offset, sizeof(T));
    }
    return value;
}

template <typename T>
void WriteAt(std::vector<u8>& bytes, size_t offset, T value) {
    if (offset + sizeof(T) <= bytes.size()) {
        std::memcpy(bytes.data() + offset, &value, sizeof(T));
    }
}

bool Covers(s64 outer_off, u64 outer_size, s64 inner_off, u64 inner_size) {
    if (outer_off > inner_off) {
        return false;
    }
    const u64 delta = static_cast<u64>(inner_off) - static_cast<u64>(outer_off);
    return delta <= outer_size && inner_size <= outer_size - delta;
}

std::vector<u8> Copy(std::span<const u8> bytes) {
    return {bytes.begin(), bytes.end()};
}

constexpr size_t RemapEntrySize = 20;
constexpr u32 DefaultBigPageSize = 0x20000;

constexpr size_t AllocAsBigPageSize = 8;
constexpr size_t AllocSpaceOffset = 16;
constexpr size_t AllocSpaceSize = 24;
constexpr size_t FreeSpaceOffset = 0;
constexpr size_t MapBufferFlags = 0;
constexpr size_t MapBufferHandle = 8;
constexpr size_t MapBufferBufferOffset = 16;
constexpr size_t MapBufferMappingSize = 24;
constexpr size_t MapBufferOffset = 32;
constexpr size_t MapBufferSize = 40;
constexpr u32 MapBufferRemapFlag = 1u << 8;
constexpr size_t UnmapBufferOffset = 0;
constexpr size_t RemapHandle = 4;
constexpr size_t RemapHandleOffset = 8;
constexpr size_t RemapAsOffset = 12;
constexpr size_t RemapBigPages = 16;
constexpr size_t NvmapHandleOut = 4;
constexpr size_t NvmapHandleIn = 0;

}

IoctlJournal::SeqKey IoctlJournal::Add(Entry&& entry) {
    const SeqKey seq{next_seq++, 0};
    AddAt(seq, std::move(entry));
    return seq;
}

void IoctlJournal::AddAt(SeqKey key, Entry&& entry) {
    live.emplace(key, std::move(entry));
    if (live.size() > MaxEntries) {
        SetTaint(fmt::format("more than {} live entries", MaxEntries));
    }
}

void IoctlJournal::TrackMapping(SeqKey seq, u32 handle) {
    if (handle == 0) {
        return;
    }
    const auto it = nvmap_handles.find(handle);
    if (it == nvmap_handles.end()) {
        return;
    }
    it->second.live_mappings.insert(seq);
    mapping_handles.emplace(seq, handle);
}

void IoctlJournal::SetTaint(std::string reason) {
    if (tainted.load(std::memory_order_relaxed) || !taint.empty()) {
        return;
    }
    taint = std::move(reason);
    tainted.store(true, std::memory_order_release);
    try {
        LOG_WARNING(Service_NVDRV, "Save states: nvdrv ioctl journal can't be replayed ({}); saving "
                                   "is refused until the next boot",
                    taint);
    } catch (...) {
    }
}

void IoctlJournal::InvalidateLocked(const char* reason) noexcept {
    if (taint_reason == nullptr) {
        taint_reason = reason;
    }
    tainted.store(true, std::memory_order_release);
    live.clear();
    settings.clear();
    as_big_page_sizes.clear();
    as_spaces.clear();
    as_maps.clear();
    as_remaps.clear();
    nvmap_handles.clear();
    mapping_handles.clear();
}

void IoctlJournal::Record(DeviceFD fd, JournalDevice device, Ioctl command, u8 kind,
                          std::span<const u8> input, std::span<const u8> inline_input,
                          std::span<const u8> output, size_t inline_output_size,
                          NvResult result) {
    const Op op = Classify(device, command, kind);
    if (op == Op::Stateless) {
        return;
    }
    if (tainted.load(std::memory_order_acquire)) {
        return;
    }
    bool failed = false;
    {
        std::scoped_lock lk{mutex};
        if (tainted.load(std::memory_order_relaxed) || !taint.empty()) {
            return;
        }
        try {
            RecordLocked(fd, device, command, kind, op, input, inline_input, output,
                         inline_output_size, result);
        } catch (...) {
            InvalidateLocked("journal recording failed");
            failed = true;
        }
    }
    if (failed) {
        try {
            LOG_WARNING(Service_NVDRV,
                        "Save states: nvdrv ioctl journal recording failed; saving is refused "
                        "until the next boot");
        } catch (...) {
        }
    }
}

void IoctlJournal::OnClose(DeviceFD fd, JournalDevice device) {
    if (tainted.load(std::memory_order_acquire)) {
        return;
    }
    bool failed = false;
    {
        std::scoped_lock lk{mutex};
        if (tainted.load(std::memory_order_relaxed) || !taint.empty()) {
            return;
        }
        try {
            OnCloseLocked(fd, device);
        } catch (...) {
            InvalidateLocked("journal close failed");
            failed = true;
        }
    }
    if (failed) {
        try {
            LOG_WARNING(Service_NVDRV,
                        "Save states: nvdrv ioctl journal close cleanup failed; saving is refused "
                        "until the next boot");
        } catch (...) {
        }
    }
}

void IoctlJournal::RecordLocked(DeviceFD fd, JournalDevice device, Ioctl command, u8 kind, Op op,
                                std::span<const u8> input, std::span<const u8> inline_input,
                                std::span<const u8> output, size_t inline_output_size,
                                NvResult result) {
    if (result != NvResult::Success) {
        if (op == Op::AsRemap || op == Op::AsFreeSpace) {
            SetTaint(fmt::format("fd {} device {} ioctl {:08X} failed ({})", fd,
                                 static_cast<u32>(device), command.raw,
                                 static_cast<u32>(result)));
        }
        return;
    }
    if (op == Op::Taint) {
        SetTaint(fmt::format("fd {} device {} ioctl {:08X} (variant {})", fd,
                             static_cast<u32>(device), command.raw, kind));
        return;
    }
    const auto make = [&](bool compare) {
        return Entry{
            .fd = fd,
            .command = command.raw,
            .kind = kind,
            .device = static_cast<u8>(device),
            .compare_output = static_cast<u8>(compare ? 1 : 0),
            .inline_output_size = static_cast<u32>(inline_output_size),
            .input = Copy(input),
            .inline_input = Copy(inline_input),
            .output = Copy(output),
        };
    };
    switch (op) {
    case Op::Setting: {
        const auto key = std::make_pair(fd, command.raw);
        if (const auto it = settings.find(key); it != settings.end()) {
            Erase(it->second);
        }
        settings[key] = Add(make(false));
        break;
    }
    case Op::Keep:
        Add(make(false));
        break;
    case Op::NvmapCreate: {
        const u32 handle = ReadAt<u32>(output, NvmapHandleOut);
        auto& object = nvmap_handles[handle];
        if (!object.live_mappings.empty()) {
            SetTaint(fmt::format("nvmap handle {:08X} reused while still mapped", handle));
            return;
        }
        object = {};
        object.references = 1;
        object.entries.push_back(Add(make(true)));
        break;
    }
    case Op::NvmapFromId: {
        const u32 handle = ReadAt<u32>(output, NvmapHandleOut);
        const auto it = nvmap_handles.find(handle);
        if (it == nvmap_handles.end()) {
            SetTaint(fmt::format("nvmap FromId of handle {:#x} the journal didn't create", handle));
            return;
        }
        ++it->second.references;
        it->second.from_ids.push_back(Add(make(true)));
        break;
    }
    case Op::NvmapAlloc: {
        const u32 handle = ReadAt<u32>(input, NvmapHandleIn);
        const auto it = nvmap_handles.find(handle);
        if (it == nvmap_handles.end()) {
            SetTaint(fmt::format("nvmap Alloc of handle {:#x} the journal didn't create", handle));
            return;
        }
        it->second.entries.push_back(Add(make(false)));
        break;
    }
    case Op::NvmapFree: {
        const u32 handle = ReadAt<u32>(input, NvmapHandleIn);
        const auto it = nvmap_handles.find(handle);
        if (it == nvmap_handles.end()) {
            return;
        }
        auto& object = it->second;
        if (object.references <= 0) {
            return;
        }
        if (--object.references <= 0) {
            for (const SeqKey& seq : object.from_ids) {
                Erase(seq);
            }
            object.from_ids.clear();
            if (object.live_mappings.empty()) {
                for (const SeqKey& seq : object.entries) {
                    Erase(seq);
                }
                nvmap_handles.erase(it);
            } else {
                object.entries.push_back(Add(make(false)));
            }
        } else if (!object.from_ids.empty()) {
            Erase(object.from_ids.back());
            object.from_ids.pop_back();
        } else {
            object.entries.push_back(Add(make(false)));
        }
        break;
    }
    case Op::AsAllocAs: {
        const u32 big_page_size = ReadAt<u32>(input, AllocAsBigPageSize);
        as_big_page_sizes[fd] = big_page_size != 0 ? big_page_size : DefaultBigPageSize;
        Add(make(false));
        break;
    }
    case Op::AsAllocSpace: {
        if (output.size() < AllocSpaceSize) {
            SetTaint("short AllocSpace");
            return;
        }
        const u64 offset = ReadAt<u64>(output, AllocSpaceOffset);
        as_spaces[{fd, offset}] = Add(make(true));
        break;
    }
    case Op::AsFreeSpace: {
        const u64 offset = ReadAt<u64>(input, FreeSpaceOffset);
        const u32 pages = ReadAt<u32>(input, 8);
        const u32 page_size = ReadAt<u32>(input, 12);
        const u64 end = offset + u64{pages} * page_size;
        if (const auto it = as_spaces.find({fd, offset}); it != as_spaces.end()) {
            Erase(it->second);
            as_spaces.erase(it);
        }
        for (auto it = as_maps.lower_bound({fd, offset});
             it != as_maps.end() && it->first.first == fd && it->first.second < end;) {
            Erase(it->second.map);
            for (const auto& remap : it->second.remaps) {
                Erase(remap.seq);
            }
            it = as_maps.erase(it);
        }
        if (auto it = as_remaps.lower_bound({fd, 0});
            it != as_remaps.end() && it->first.first == fd) {
            const auto bps_it = as_big_page_sizes.find(fd);
            if (bps_it == as_big_page_sizes.end() || bps_it->second == 0) {
                SetTaint(fmt::format("FreeSpace on fd {} without a known big-page size", fd));
                return;
            }
            const u64 big_page_size = bps_it->second;
            while (it != as_remaps.end() && it->first.first == fd) {
                const u64 remap_start = u64{it->first.second} * big_page_size;
                const u64 remap_end = remap_start + u64{it->second.big_pages} * big_page_size;
                if (remap_start >= end) {
                    break;
                }
                if (remap_end > offset) {
                    Erase(it->second.seq);
                    it = as_remaps.erase(it);
                } else {
                    ++it;
                }
            }
        }
        break;
    }
    case Op::AsMap: {
        if (output.size() < MapBufferSize) {
            SetTaint("short MapBufferEx");
            return;
        }
        const u32 flags = ReadAt<u32>(input, MapBufferFlags);
        const u64 offset = ReadAt<u64>(output, MapBufferOffset);
        const auto key = std::make_pair(fd, offset);
        if ((flags & MapBufferRemapFlag) != 0) {
            const auto it = as_maps.find(key);
            if (it == as_maps.end()) {
                SetTaint(fmt::format("MapBufferEx remap of {:#x}, which the journal didn't map",
                                     offset));
                return;
            }
            const s64 buffer_offset = ReadAt<s64>(input, MapBufferBufferOffset);
            const u64 mapping_size = ReadAt<u64>(input, MapBufferMappingSize);
            if (buffer_offset < 0 || static_cast<u64>(buffer_offset) > it->second.size ||
                mapping_size > it->second.size - static_cast<u64>(buffer_offset)) {
                SetTaint(fmt::format("MapBufferEx remap at {:#x} (offset {:#x}, size {:#x}) "
                                     "extends past mapping size {:#x}",
                                     offset, buffer_offset, mapping_size, it->second.size));
                return;
            }
            std::erase_if(it->second.remaps, [&](const AsMapRemap& old) {
                if (Covers(buffer_offset, mapping_size, old.buffer_offset, old.size)) {
                    Erase(old.seq);
                    return true;
                }
                return false;
            });
            it->second.remaps.push_back({buffer_offset, mapping_size, Add(make(false))});
            break;
        }
        u64 map_size = ReadAt<u64>(input, MapBufferMappingSize);
        if (map_size == 0) {
            map_size = NvmapHandleSize(ReadAt<u32>(input, MapBufferHandle));
        }
        if (map_size == 0) {
            SetTaint(fmt::format("MapBufferEx at {:#x} of a handle with an unknown size", offset));
            return;
        }
        if (map_size > (std::numeric_limits<u64>::max)() - offset) {
            SetTaint(fmt::format("MapBufferEx at {:#x}+{:#x} overflows address range", offset,
                                 map_size));
            return;
        }
        if (const auto it = as_maps.find(key); it != as_maps.end() && map_size < it->second.size) {
            SetTaint(fmt::format("MapBufferEx at {:#x} replaced a larger mapping and left its tail",
                                 offset));
            return;
        }
        const u64 end = offset + map_size;
        const auto overlap_it = as_maps.lower_bound(key);
        if (overlap_it != as_maps.begin()) {
            const auto prev = std::prev(overlap_it);
            if (prev->first.first == fd && prev->second.size > offset - prev->first.second) {
                SetTaint(fmt::format("MapBufferEx at {:#x}+{:#x} overlaps mapping at {:#x}",
                                     offset, map_size, prev->first.second));
                return;
            }
        }
        auto next = overlap_it;
        if (next != as_maps.end() && next->first == key) {
            ++next;
        }
        if (next != as_maps.end() && next->first.first == fd && next->first.second < end) {
            SetTaint(fmt::format("MapBufferEx at {:#x}+{:#x} overlaps mapping at {:#x}", offset,
                                 map_size, next->first.second));
            return;
        }
        if (!DropRemapsUnder(fd, offset, map_size)) {
            return;
        }
        if (const auto it = as_maps.find(key); it != as_maps.end()) {
            Erase(it->second.map);
            for (const auto& remap : it->second.remaps) {
                Erase(remap.seq);
            }
        }
        const SeqKey seq = Add(make(true));
        TrackMapping(seq, ReadAt<u32>(input, MapBufferHandle));
        as_maps[key] = AsMapping{.map = seq, .size = map_size};
        break;
    }
    case Op::AsUnmap: {
        const u64 offset = ReadAt<u64>(input, UnmapBufferOffset);
        if (const auto it = as_maps.find({fd, offset}); it != as_maps.end()) {
            const u64 map_size = it->second.size;
            Erase(it->second.map);
            for (const auto& remap : it->second.remaps) {
                Erase(remap.seq);
            }
            as_maps.erase(it);
            TrimRemapsUnder(fd, offset, map_size);
        }
        break;
    }
    case Op::AsRemap: {
        if (input.size() % RemapEntrySize != 0) {
            SetTaint("Remap with a partial entry");
            return;
        }
        for (size_t offset = 0; offset < input.size(); offset += RemapEntrySize) {
            const auto one = input.subspan(offset, RemapEntrySize);
            const u32 as_offset = ReadAt<u32>(one, RemapAsOffset);
            const u32 big_pages = ReadAt<u32>(one, RemapBigPages);
            if (big_pages == 0) {
                continue;
            }
            const u64 new_end = u64{as_offset} + big_pages;
            if (!TrimRemapRange(fd, as_offset, new_end)) {
                return;
            }
            Ioctl single{};
            single.raw = command.raw;
            single.length.Assign(static_cast<u32>(RemapEntrySize));
            Entry entry{
                .fd = fd,
                .command = single.raw,
                .kind = kind,
                .device = static_cast<u8>(device),
                .input = Copy(one),
                .output = Copy(one),
            };
            const u32 new_handle = ReadAt<u32>(one, RemapHandle);
            const SeqKey new_seq = Add(std::move(entry));
            TrackMapping(new_seq, new_handle);
            as_remaps[{fd, as_offset}] = {big_pages, new_seq};
        }
        break;
    }
    case Op::Stateless:
    case Op::Taint:
        break;
    }
}

bool IoctlJournal::DropRemapsUnder(s32 fd, u64 offset, u64 size) {
    auto it = as_remaps.lower_bound({fd, 0});
    if (it == as_remaps.end() || it->first.first != fd) {
        return true;
    }
    const auto bps_it = as_big_page_sizes.find(fd);
    if (bps_it == as_big_page_sizes.end() || bps_it->second == 0) {
        SetTaint(fmt::format("MapBufferEx on fd {} without a known big-page size", fd));
        return false;
    }
    const u64 big_page_size = bps_it->second;
    const u64 end = offset + size;
    std::vector<std::pair<s32, u32>> covered;
    for (; it != as_remaps.end() && it->first.first == fd; ++it) {
        const u64 remap_start = u64{it->first.second} * big_page_size;
        const u64 remap_end = remap_start + u64{it->second.big_pages} * big_page_size;
        if (remap_end <= offset || remap_start >= end) {
            continue;
        }
        if (remap_start < offset || remap_end > end) {
            SetTaint(fmt::format("MapBufferEx at {:#x} partly covers a sparse remap", offset));
            return false;
        }
        covered.push_back(it->first);
    }
    for (const auto& key : covered) {
        const auto found = as_remaps.find(key);
        if (found == as_remaps.end()) {
            continue;
        }
        const SeqKey seq = found->second.seq;
        as_remaps.erase(found);
        Erase(seq);
    }
    return true;
}

bool IoctlJournal::TrimRemapRange(s32 fd, u32 start_page, u64 end_page) {
    auto it = as_remaps.lower_bound({fd, start_page});
    if (it != as_remaps.begin()) {
        const auto prev = std::prev(it);
        if (prev->first.first == fd &&
            u64{prev->first.second} + prev->second.big_pages > start_page) {
            it = prev;
        }
    }
    while (it != as_remaps.end() && it->first.first == fd && u64{it->first.second} < end_page) {
        const u32 old_start = it->first.second;
        const u32 old_pages = it->second.big_pages;
        const u64 old_end = u64{old_start} + old_pages;
        const SeqKey old_seq = it->second.seq;
        it = as_remaps.erase(it);

        const auto live_it = live.find(old_seq);
        if (live_it == live.end()) {
            continue;
        }
        const Entry old_entry = live_it->second;
        const u32 old_handle = ReadAt<u32>(old_entry.input, RemapHandle);
        bool reused_old_key = false;

        if (old_start < start_page) {
            const u32 left_pages = start_page - old_start;
            Entry left = old_entry;
            WriteAt<u32>(left.input, RemapBigPages, left_pages);
            WriteAt<u32>(left.output, RemapBigPages, left_pages);
            live_it->second = std::move(left);
            as_remaps[{fd, old_start}] = {left_pages, old_seq};
            reused_old_key = true;
        }
        if (old_end > end_page) {
            const u32 right_start = static_cast<u32>(end_page);
            const u32 right_pages = static_cast<u32>(old_end - end_page);
            const u32 delta = right_start - old_start;
            Entry right = old_entry;
            WriteAt<u32>(right.input, RemapAsOffset, right_start);
            WriteAt<u32>(right.output, RemapAsOffset, right_start);
            WriteAt<u32>(right.input, RemapBigPages, right_pages);
            WriteAt<u32>(right.output, RemapBigPages, right_pages);
            if (old_handle != 0) {
                const u32 handle_offset = ReadAt<u32>(right.input, RemapHandleOffset) + delta;
                WriteAt<u32>(right.input, RemapHandleOffset, handle_offset);
                WriteAt<u32>(right.output, RemapHandleOffset, handle_offset);
            }
            if (!reused_old_key) {
                live_it->second = std::move(right);
                as_remaps[{fd, right_start}] = {right_pages, old_seq};
                reused_old_key = true;
            } else {
                const auto upper = live.lower_bound(SeqKey{old_seq.first + 1, 0});
                u32 next_sub = 1;
                if (upper != live.begin() && std::prev(upper)->first.first == old_seq.first) {
                    const u32 max_sub = std::prev(upper)->first.second;
                    if (max_sub == (std::numeric_limits<u32>::max)()) {
                        SetTaint("AsRemap split sub-index overflow");
                        return false;
                    }
                    next_sub = max_sub + 1;
                }
                const SeqKey right_seq{old_seq.first, next_sub};
                AddAt(right_seq, std::move(right));
                TrackMapping(right_seq, old_handle);
                as_remaps[{fd, right_start}] = {right_pages, right_seq};
            }
            break;
        }
        if (!reused_old_key) {
            Erase(old_seq);
        }
    }
    return true;
}

void IoctlJournal::TrimRemapsUnder(s32 fd, u64 offset, u64 size) {
    if (size == 0) {
        return;
    }
    auto it = as_remaps.lower_bound({fd, 0});
    if (it == as_remaps.end() || it->first.first != fd) {
        return;
    }
    const auto bps_it = as_big_page_sizes.find(fd);
    if (bps_it == as_big_page_sizes.end() || bps_it->second == 0) {
        SetTaint(fmt::format("UnmapBuffer on fd {} without a known big-page size", fd));
        return;
    }
    const u64 big_page_size = bps_it->second;
    if (size > (std::numeric_limits<u64>::max)() - offset) {
        SetTaint(fmt::format("UnmapBuffer at {:#x} overflows address range", offset));
        return;
    }
    const u64 end = offset + size;
    bool overlaps = false;
    for (; it != as_remaps.end() && it->first.first == fd; ++it) {
        const u64 remap_start = u64{it->first.second} * big_page_size;
        const u64 remap_end = remap_start + u64{it->second.big_pages} * big_page_size;
        if (remap_start >= end) {
            break;
        }
        if (remap_end > offset) {
            overlaps = true;
            break;
        }
    }
    if (!overlaps) {
        return;
    }
    if ((offset % big_page_size) != 0 || (size % big_page_size) != 0 ||
        offset / big_page_size > (std::numeric_limits<u32>::max)()) {
        SetTaint(fmt::format("UnmapBuffer at {:#x}+{:#x} unaligned with sparse remap", offset,
                             size));
        return;
    }
    const u32 start_page = static_cast<u32>(offset / big_page_size);
    const u64 end_page = end / big_page_size;
    (void)TrimRemapRange(fd, start_page, end_page);
}

}
