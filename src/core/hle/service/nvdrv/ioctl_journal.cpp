// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <cstring>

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

// Field offsets of the ioctl structs the journal looks into (nvhost_as_gpu.h, nvmap.h).
constexpr size_t AllocAsBigPageSize = 8;     // IoctlAllocAsEx::big_page_size
constexpr size_t AllocSpaceOffset = 16;      // IoctlAllocSpace::offset
constexpr size_t AllocSpaceSize = 24;
constexpr size_t FreeSpaceOffset = 0;        // IoctlFreeSpace::offset
constexpr size_t MapBufferFlags = 0;         // IoctlMapBufferEx::flags
constexpr size_t MapBufferBufferOffset = 16; // IoctlMapBufferEx::buffer_offset
constexpr size_t MapBufferMappingSize = 24;  // IoctlMapBufferEx::mapping_size
constexpr size_t MapBufferOffset = 32;       // IoctlMapBufferEx::offset
constexpr size_t MapBufferSize = 40;
constexpr u32 MapBufferRemapFlag = 1u << 8;  // MappingFlags::Remap
constexpr size_t UnmapBufferOffset = 0;      // IoctlUnmapBuffer::offset
constexpr size_t RemapHandle = 4;            // IoctlRemapEntry::handle
constexpr size_t RemapHandleOffset = 8;      // IoctlRemapEntry::handle_offset_big_pages
constexpr size_t RemapAsOffset = 12;         // IoctlRemapEntry::as_offset_big_pages
constexpr size_t RemapBigPages = 16;         // IoctlRemapEntry::big_pages
constexpr size_t NvmapHandleOut = 4;        // IocCreateParams / IocFromIdParams::handle
constexpr size_t NvmapHandleIn = 0;         // IocAllocParams / IocFreeParams::handle

} // namespace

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
        case 0x9: // IocParam
        case 0xe: // IocGetId
            return Op::Stateless;
        default:
            return Op::Taint;
        }
    case JournalDevice::AsGpu:
        if (group != 'A') {
            return Op::Taint;
        }
        if (kind == 3) {
            return cmd == 0x8 ? Op::Stateless : Op::Taint; // GetVARegions3
        }
        if (kind != 1) {
            return Op::Taint;
        }
        switch (cmd) {
        case 0x1: // BindChannel
            return Op::Keep;
        case 0x9: // AllocAsEx
            return Op::AsAllocAs;
        case 0xb: // GetSyncRoMap: maps the syncpoint shim once
            return Op::Setting;
        case 0x2:
            return Op::AsAllocSpace;
        case 0x3:
            return Op::AsFreeSpace;
        case 0x5:
            return Op::AsUnmap;
        case 0x6:
            return Op::AsMap;
        case 0x8: // GetVARegions1
            return Op::Stateless;
        case 0x14:
            return Op::AsRemap;
        default:
            return Op::Taint;
        }
    case JournalDevice::Gpu:
        if (kind == 3) {
            return Op::Stateless; // Switch 2 unknown ioctls: zeroed replies
        }
        if (kind == 2) {
            return Op::Stateless; // SubmitGPFIFO with inline entries, Switch 2 stubs
        }
        switch (group) {
        case 0x0:
            return Op::Stateless; // GetWaitbase
        case 'H':
            switch (cmd) {
            case 0x8:  // SubmitGPFIFO: engine state is saved on its own
            case 0x1b: // SubmitGPFIFO (kickoff)
                return Op::Stateless;
            case 0x1:  // SetNVMAPfd
            case 0x3:  // ChannelSetTimeout
            case 0xb:  // ZCullBind
            case 0xc:  // SetErrorNotifier
            case 0xd:  // SetChannelPriority
            case 0x1d: // ChannelSetTimeslice
                return Op::Setting;
            case 0x9:  // AllocateObjectContext: one per class
            case 0x18: // AllocGPFIFOEx
            case 0x1a: // AllocGPFIFOEx2
                return Op::Keep;
            default:
                return Op::Stateless; // Switch 2 unknown ioctls: echo stubs
            }
        case 'G':
            return cmd == 0x14 ? Op::Setting : Op::Stateless; // SetClientData / GetClientData
        default:
            return Op::Stateless;
        }
    case JournalDevice::CtrlGpu:
        if (kind == 1 && group == 'G' && cmd == 0x3) {
            // ZBCSetTable: adds to (or refcounts) the device's clear-value table; replaying the
            // calls in order rebuilds it (Yoshi sets entries at boot).
            return Op::Keep;
        }
        return Op::Stateless; // queries, FlushL2, Switch 2 stubs
    case JournalDevice::Ctrl:
        if (kind == 1 && group == 0x0 && cmd == 0x1b) {
            return Op::Stateless; // NvOsGetConfigU32
        }
        return Op::Taint; // syncpoint events and waits
    case JournalDevice::Other:
        return Op::Taint;
    }
    return Op::Taint;
}

u64 IoctlJournal::Add(Entry&& entry) {
    const u64 seq = next_seq++;
    live.emplace(seq, std::move(entry));
    if (live.size() > MaxEntries) {
        SetTaint(fmt::format("more than {} live entries", MaxEntries));
    }
    return seq;
}

void IoctlJournal::Erase(u64 seq) {
    live.erase(seq);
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
    if (op == Op::Stateless || result != NvResult::Success) {
        return;
    }
    std::scoped_lock lk{mutex};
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
            return; // a handle an HLE service made for itself
        }
        auto& object = it->second;
        if (--object.references <= 0) {
            for (const u64 seq : object.entries) {
                Erase(seq);
            }
            for (const u64 seq : object.from_ids) {
                Erase(seq);
            }
            nvmap_handles.erase(it);
        } else if (!object.from_ids.empty()) {
            Erase(object.from_ids.back());
            object.from_ids.pop_back();
        } else {
            // Drops the Create's own reference while FromId ones remain: keep the Free.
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
        // Fixed mappings inside the space go with it.
        for (auto it = as_maps.lower_bound({fd, offset});
             it != as_maps.end() && it->first.first == fd && it->first.second < end;) {
            Erase(it->second.map);
            for (const auto& remap : it->second.remaps) {
                Erase(remap.seq);
            }
            it = as_maps.erase(it);
        }
        // Sparse remaps inside the space go with it too.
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
        if (const auto it = as_maps.find(key); it != as_maps.end()) {
            Erase(it->second.map);
            for (const auto& remap : it->second.remaps) {
                Erase(remap.seq);
            }
        }
        as_maps[key] = AsMapping{.map = Add(make(true))};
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
        // Keep non-overlapping page ranges by trimming/splitting earlier remaps on partial overlap.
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
                const u64 old_seq = it->second.seq;
                it = as_remaps.erase(it);

                const auto live_it = live.find(old_seq);
                if (live_it == live.end()) {
                    continue;
                }
                const Entry old_entry = live_it->second;
                Erase(old_seq);

                if (old_start < as_offset) {
                    const u32 left_pages = as_offset - old_start;
                    Entry left = old_entry;
                    WriteAt<u32>(left.input, RemapBigPages, left_pages);
                    WriteAt<u32>(left.output, RemapBigPages, left_pages);
                    as_remaps[{fd, old_start}] = {left_pages, Add(std::move(left))};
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
                    if (ReadAt<u32>(right.input, RemapHandle) != 0) {
                        const u32 handle_offset =
                            ReadAt<u32>(right.input, RemapHandleOffset) + delta;
                        WriteAt<u32>(right.input, RemapHandleOffset, handle_offset);
                        WriteAt<u32>(right.output, RemapHandleOffset, handle_offset);
                    }
                    as_remaps[{fd, right_start}] = {right_pages, Add(std::move(right))};
                    break;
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
            as_remaps[{fd, as_offset}] = {big_pages, Add(std::move(entry))};
        }
        break;
    }
    case Op::Stateless:
    case Op::Taint:
        break;
    }
}

void IoctlJournal::OnClose(DeviceFD fd, JournalDevice device) {
    std::scoped_lock lk{mutex};
    if (device == JournalDevice::Nvmap) {
        // nvmap handles outlive the fd that made them: replay them through any nvmap fd.
        for (auto& [seq, entry] : live) {
            if (entry.fd == fd) {
                entry.fd = -1;
            }
        }
        return;
    }
    std::erase_if(live, [fd, device](const auto& item) {
        const Entry& e = item.second;
        if (e.fd == fd) {
            return true;
        }
        // An address space's BindChannel names the channel fd in its input: once that channel
        // is closed the bind is gone too (and the fd number may come back as another device).
        if (device == JournalDevice::Gpu && e.device == static_cast<u8>(JournalDevice::AsGpu)) {
            Ioctl command{};
            command.raw = e.command;
            if (e.kind == 1 && command.group == 'A' && command.cmd == 0x1 &&
                e.input.size() >= sizeof(s32)) {
                s32 bound{};
                std::memcpy(&bound, e.input.data(), sizeof(bound));
                return bound == fd;
            }
        }
        return false;
    });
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

} // namespace Service::Nvidia
