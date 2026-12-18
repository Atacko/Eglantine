// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <cstring>
#include <unordered_map>

#include <fmt/format.h>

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
    if (tainted.load(std::memory_order_acquire)) {
        return;
    }
    std::scoped_lock lk{mutex};
    if (tainted.load(std::memory_order_relaxed) || !taint.empty()) {
        return;
    }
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
    if (tainted.load(std::memory_order_relaxed)) {
        error = taint_reason != nullptr ? taint_reason : "journal recording failed";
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
    return live.empty() && !tainted.load(std::memory_order_relaxed) && taint.empty();
}

}
