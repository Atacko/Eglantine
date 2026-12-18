// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <cstring>
#include <limits>
#include <unordered_map>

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

JournalDevice IoctlJournal::DeviceFor(std::string_view name) {
    if (name == "/dev/nvmap") {
        return JournalDevice::Nvmap;
    }
    if (name == "/dev/nvhost-as-gpu") {
        return JournalDevice::AsGpu;
    }
    if (name == "/dev/nvhost-gpu") {
        return JournalDevice::Gpu;
    }
    if (name == "/dev/nvhost-ctrl-gpu") {
        return JournalDevice::CtrlGpu;
    }
    if (name == "/dev/nvhost-ctrl") {
        return JournalDevice::Ctrl;
    }
    return JournalDevice::Other;
}

bool IoctlJournal::IsRecordable(JournalDevice device, Ioctl command, u8 kind) {
    const Op op = Classify(device, command, kind);
    return op != Op::Stateless && op != Op::Taint;
}

IoctlJournal::Op IoctlJournal::Classify(JournalDevice device, Ioctl command, u8 kind) {
    const u32 group = command.group;
    const u32 cmd = command.cmd;
    switch (device) {
    case JournalDevice::Stub:
        return Op::Stateless;
    case JournalDevice::Nvmap:
        if (kind != 1 || group != 0x1) {
            return Op::Taint;
        }
        switch (cmd) {
        case 0x1:
            return Op::NvmapCreate;
        case 0x3:
            return Op::NvmapFromId;
        case 0x4:
            return Op::NvmapAlloc;
        case 0x5:
            return Op::NvmapFree;
        case 0x9:
        case 0xe:
            return Op::Stateless;
        default:
            return Op::Taint;
        }
    case JournalDevice::AsGpu:
        if (group != 'A') {
            return Op::Taint;
        }
        if (kind == 3) {
            return cmd == 0x8 ? Op::Stateless : Op::Taint;
        }
        if (kind != 1) {
            return Op::Taint;
        }
        switch (cmd) {
        case 0x1:
            return Op::Keep;
        case 0x9:
            return Op::AsAllocAs;
        case 0xb:
            return Op::Setting;
        case 0x2:
            return Op::AsAllocSpace;
        case 0x3:
            return Op::AsFreeSpace;
        case 0x5:
            return Op::AsUnmap;
        case 0x6:
            return Op::AsMap;
        case 0x8:
            return Op::Stateless;
        case 0x14:
            return Op::AsRemap;
        default:
            return Op::Taint;
        }
    case JournalDevice::Gpu:
        if (kind == 3) {
            return Op::Stateless;
        }
        if (kind == 2) {
            return Op::Stateless;
        }
        switch (group) {
        case 0x0:
            return Op::Stateless;
        case 'H':
            switch (cmd) {
            case 0x8:
            case 0x1b:
                return Op::Stateless;
            case 0x1:
            case 0x3:
            case 0xb:
            case 0xc:
            case 0xd:
            case 0x1d:
                return Op::Setting;
            case 0x9:
            case 0x18:
            case 0x1a:
                return Op::Keep;
            default:
                return Op::Stateless;
            }
        case 'G':
            return cmd == 0x14 ? Op::Setting : Op::Stateless;
        default:
            return Op::Stateless;
        }
    case JournalDevice::CtrlGpu:
        if (kind == 1 && group == 'G' && cmd == 0x3) {
            return Op::Keep;
        }
        return Op::Stateless;
    case JournalDevice::Ctrl:
        if (kind == 1 && group == 0x0 && cmd == 0x1b) {
            return Op::Stateless;
        }
        return Op::Taint;
    case JournalDevice::Other:
        return Op::Taint;
    }
    return Op::Taint;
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

void IoctlJournal::UntrackMapping(SeqKey seq) {
    const auto mh = mapping_handles.find(seq);
    if (mh == mapping_handles.end()) {
        return;
    }
    const u32 handle = mh->second;
    mapping_handles.erase(mh);
    const auto it = nvmap_handles.find(handle);
    if (it == nvmap_handles.end()) {
        return;
    }
    auto& object = it->second;
    object.live_mappings.erase(seq);
    if (object.references <= 0 && object.live_mappings.empty()) {
        for (const SeqKey& entry_seq : object.entries) {
            live.erase(entry_seq);
        }
        for (const SeqKey& from_seq : object.from_ids) {
            live.erase(from_seq);
        }
        nvmap_handles.erase(it);
    }
}

void IoctlJournal::Erase(SeqKey seq) {
    live.erase(seq);
    UntrackMapping(seq);
}

void IoctlJournal::SetTaint(std::string reason) {
    if (!taint.empty()) {
        return;
    }
    taint = std::move(reason);
    LOG_WARNING(Service_NVDRV, "Save states: nvdrv ioctl journal can't be replayed ({}); saving "
                               "is refused until the next boot",
                taint);
}

void IoctlJournal::Record(DeviceFD fd, JournalDevice device, Ioctl command, u8 kind,
                          std::span<const u8> input, std::span<const u8> inline_input,
                          std::span<const u8> output, size_t inline_output_size,
                          NvResult result) {
    const Op op = Classify(device, command, kind);
    if (op == Op::Stateless) {
        return;
    }
    std::scoped_lock lk{mutex};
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
    if (!taint.empty()) {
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
        if (const auto it = as_maps.find(key); it != as_maps.end() && map_size < it->second.size) {
            SetTaint(fmt::format("MapBufferEx at {:#x} replaced a larger mapping and left its tail",
                                 offset));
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
            Erase(it->second.map);
            for (const auto& remap : it->second.remaps) {
                Erase(remap.seq);
            }
            as_maps.erase(it);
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
            auto it = as_remaps.lower_bound({fd, as_offset});
            if (it != as_remaps.begin()) {
                const auto prev = std::prev(it);
                if (prev->first.first == fd &&
                    u64{prev->first.second} + prev->second.big_pages > as_offset) {
                    it = prev;
                }
            }
            while (it != as_remaps.end() && it->first.first == fd &&
                   u64{it->first.second} < new_end) {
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

                if (old_start < as_offset) {
                    const u32 left_pages = as_offset - old_start;
                    Entry left = old_entry;
                    WriteAt<u32>(left.input, RemapBigPages, left_pages);
                    WriteAt<u32>(left.output, RemapBigPages, left_pages);
                    live_it->second = std::move(left);
                    as_remaps[{fd, old_start}] = {left_pages, old_seq};
                    reused_old_key = true;
                }
                if (old_end > new_end) {
                    const u32 right_start = static_cast<u32>(new_end);
                    const u32 right_pages = static_cast<u32>(old_end - new_end);
                    const u32 delta = right_start - old_start;
                    Entry right = old_entry;
                    WriteAt<u32>(right.input, RemapAsOffset, right_start);
                    WriteAt<u32>(right.output, RemapAsOffset, right_start);
                    WriteAt<u32>(right.input, RemapBigPages, right_pages);
                    WriteAt<u32>(right.output, RemapBigPages, right_pages);
                    if (old_handle != 0) {
                        const u32 handle_offset =
                            ReadAt<u32>(right.input, RemapHandleOffset) + delta;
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
                        if (upper != live.begin() &&
                            std::prev(upper)->first.first == old_seq.first) {
                            const u32 max_sub = std::prev(upper)->first.second;
                            if (max_sub == (std::numeric_limits<u32>::max)()) {
                                SetTaint("AsRemap split sub-index overflow");
                                return;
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
        const SeqKey seq = as_remaps.at(key).seq;
        for (const auto& [other_key, other] : as_remaps) {
            if (other.seq == seq && std::ranges::find(covered, other_key) == covered.end()) {
                SetTaint(fmt::format("MapBufferEx at {:#x} covers part of a split sparse remap",
                                     offset));
                return false;
            }
        }
    }
    for (const auto& key : covered) {
        const auto found = as_remaps.find(key);
        if (found == as_remaps.end()) {
            continue;
        }
        const SeqKey seq = found->second.seq;
        as_remaps.erase(found);
        const bool still_used = std::ranges::any_of(
            as_remaps, [&](const auto& item) { return item.second.seq == seq; });
        if (!still_used) {
            Erase(seq);
        }
    }
    return true;
}

u64 IoctlJournal::NvmapHandleSize(u32 handle) const {
    const auto it = nvmap_handles.find(handle);
    if (it == nvmap_handles.end() || it->second.entries.empty()) {
        return 0;
    }
    const auto entry = live.find(it->second.entries.front());
    if (entry == live.end() || entry->second.input.size() < sizeof(u32)) {
        return 0;
    }
    return ReadAt<u32>(entry->second.input, 0);
}

void IoctlJournal::OnClose(DeviceFD fd, JournalDevice device) {
    std::scoped_lock lk{mutex};
    if (device == JournalDevice::Nvmap) {
        for (auto& [seq, entry] : live) {
            if (entry.fd == fd) {
                entry.fd = -1;
            }
        }
        return;
    }
    if (device == JournalDevice::AsGpu) {
        std::unordered_map<s32, DeviceFD> latest_bind;
        for (const auto& [seq, e] : live) {
            Ioctl command{};
            command.raw = e.command;
            if (e.kind == 1 && command.group == 'A' && command.cmd == 0x1 &&
                e.input.size() >= sizeof(s32)) {
                s32 channel_fd{};
                std::memcpy(&channel_fd, e.input.data(), sizeof(channel_fd));
                latest_bind[channel_fd] = e.fd;
            }
        }
        if (std::ranges::any_of(latest_bind, [fd](const auto& bind) { return bind.second == fd; })) {
            SetTaint(fmt::format("address space fd {} closed while a GPU channel was still "
                                 "bound to it",
                                 fd));
        }
    }
    std::vector<SeqKey> removed;
    for (auto it = live.begin(); it != live.end();) {
        const Entry& e = it->second;
        bool remove = e.fd == fd;
        if (!remove && device == JournalDevice::Gpu &&
            e.device == static_cast<u8>(JournalDevice::AsGpu)) {
            Ioctl command{};
            command.raw = e.command;
            if (e.kind == 1 && command.group == 'A' && command.cmd == 0x1 &&
                e.input.size() >= sizeof(s32)) {
                s32 bound{};
                std::memcpy(&bound, e.input.data(), sizeof(bound));
                remove = bound == fd;
            }
        }
        if (remove) {
            removed.push_back(it->first);
            it = live.erase(it);
        } else {
            ++it;
        }
    }
    for (const SeqKey& seq : removed) {
        UntrackMapping(seq);
    }
    std::erase_if(settings, [fd](const auto& item) { return item.first.first == fd; });
    as_big_page_sizes.erase(fd);
    std::erase_if(as_spaces, [fd](const auto& item) { return item.first.first == fd; });
    std::erase_if(as_maps, [fd](const auto& item) { return item.first.first == fd; });
    std::erase_if(as_remaps, [fd](const auto& item) { return item.first.first == fd; });
}

bool IoctlJournal::Snapshot(std::vector<Entry>& out, std::string& error) const {
    std::scoped_lock lk{mutex};
    if (!taint.empty()) {
        error = taint;
        return false;
    }
    out.clear();
    out.reserve(live.size());
    for (const auto& [seq, entry] : live) {
        out.push_back(entry);
    }
    return true;
}

bool IoctlJournal::Empty() const {
    std::scoped_lock lk{mutex};
    return live.empty() && taint.empty();
}

}
