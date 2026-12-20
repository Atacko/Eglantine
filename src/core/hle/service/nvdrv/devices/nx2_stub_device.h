// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <atomic>
#include <compare>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "common/logging.h"
#include "core/hle/service/nvdrv/devices/nvdevice.h"
#include "core/savestate/enabled.h"

namespace Service::Nvidia::Devices {

inline std::atomic<bool> g_nx2_driver{false};

inline NvResult Nx2UnknownIoctl(const char* device, Ioctl command, std::span<const u8> input,
                                std::span<u8> output) {
    LOG_WARNING(Service_NVDRV, "(STUBBED) Switch 2 {} ioctl={:08X} group={:01X} command={:02X} in={:#x}",
                device, command.raw, command.group, command.cmd, input.size());
    std::fill(output.begin(), output.end(), u8{0});
    std::copy_n(input.begin(), std::min(input.size(), output.size()), output.begin());
    return NvResult::Success;
}

class Nx2GpuMemoryRegistry {
public:
    using Listener = std::function<bool(u64 gpu_address, u64 cpu_address, u64 size)>;
    using UnmapListener = std::function<void(u64 gpu_address, u64 size)>;
    using ReleaseListener = std::function<void(u64 cpu_address, u64 size)>;
    using SparseListener = std::function<bool(u64 gpu_address, u64 size, bool create)>;
    using BackListener = std::function<bool(u64 gpu_address, u64 cpu_address, u64 size)>;
    using TileListener = std::function<bool(u64 gpu_address, u64 cpu_address, u64 size)>;

    static Nx2GpuMemoryRegistry& Get() {
        static Nx2GpuMemoryRegistry registry;
        return registry;
    }

    void Register(u64 address, u64 size) {
        MapAt(address, address, size);
    }

    void MapAt(u64 gpu_address, u64 cpu_address, u64 size) {
        std::scoped_lock lk{mutex};
        TrimMappings(gpu_address, size);
        mappings.push_back({gpu_address, cpu_address, size});
        for (auto& [owner, listener] : listeners) {
            if (!listener.map(gpu_address, cpu_address, size)) {
                MarkUnsaveableLocked("GPU mapping listener rejected a live update");
            }
        }
    }

    void Unmap(u64 gpu_address, u64 size) {
        std::scoped_lock lk{mutex};
        TrimMappings(gpu_address, size);
        for (auto& [owner, listener] : listeners) {
            listener.unmap(gpu_address, size);
        }
    }

    void Unregister(u64 address, u64 size) {
        Unmap(address, size);
        ReleaseBacking(address, size);
    }

    void ReleaseBacking(u64 cpu_address, u64 size) {
        {
            std::scoped_lock lk{device_mutex};
            device_ranges.erase(cpu_address);
        }
        std::scoped_lock lk{mutex};
        for (auto& [owner, listener] : listeners) {
            if (listener.release) {
                listener.release(cpu_address, size);
            }
        }
    }

    void CreateSparse(u64 gpu_address, u64 size) {
        std::scoped_lock lk{mutex};
        sparse_regions[gpu_address] = size;
        for (auto& [owner, listener] : listeners) {
            if (listener.sparse && !listener.sparse(gpu_address, size, true)) {
                MarkUnsaveableLocked("GPU sparse listener rejected a live create");
            }
        }
    }

    void DestroySparse(u64 gpu_address, u64 size) {
        std::scoped_lock lk{mutex};
        sparse_regions.erase(gpu_address);
        if (Core::SaveState::Enabled()) {
            TrimSparsePages(gpu_address, size);
        }
        for (auto& [owner, listener] : listeners) {
            if (listener.sparse) {
                listener.sparse(gpu_address, size, false);
            }
        }
    }

    void BackSparse(u64 gpu_address, u64 cpu_address, u64 size) {
        std::scoped_lock lk{mutex};
        if (Core::SaveState::Enabled()) {
            TrimSparsePages(gpu_address, size);
            if (cpu_address != 0 && size != 0) {
                sparse_pages[gpu_address] = {cpu_address, size, true};
            }
        }
        for (auto& [owner, listener] : listeners) {
            if (listener.back && !listener.back(gpu_address, cpu_address, size)) {
                MarkUnsaveableLocked("GPU sparse backing listener rejected a live update");
            }
        }
    }

    void MapSparseTile(u64 gpu_address, u64 cpu_address, u64 size) {
        std::scoped_lock lk{mutex};
        if (Core::SaveState::Enabled()) {
            TrimSparsePages(gpu_address, size);
            if (cpu_address != 0 && size != 0) {
                sparse_pages[gpu_address] = {cpu_address, size, false};
            }
        }
        for (auto& [owner, listener] : listeners) {
            if (listener.tile && !listener.tile(gpu_address, cpu_address, size)) {
                MarkUnsaveableLocked("GPU sparse tile listener rejected a live update");
            }
        }
    }

    [[nodiscard]] bool AddListener(const void* owner, Listener listener,
                                   UnmapListener unmap_listener,
                                   ReleaseListener release_listener = {},
                                   SparseListener sparse_listener = {},
                                   BackListener back_listener = {},
                                   TileListener tile_listener = {}) {
        std::scoped_lock lk{mutex};
        const bool strict = Core::SaveState::Enabled();
        for (const auto& m : mappings) {
            if (!listener(m.gpu_address, m.cpu_address, m.size) && strict) {
                return false;
            }
        }
        if (sparse_listener) {
            for (const auto& [gpu_address, size] : sparse_regions) {
                if (!sparse_listener(gpu_address, size, true) && strict) {
                    return false;
                }
            }
        }
        for (const auto& [gpu_address, page] : sparse_pages) {
            if (page.back && back_listener) {
                if (!back_listener(gpu_address, page.cpu_address, page.size) && strict) {
                    return false;
                }
            } else if (!page.back && tile_listener) {
                if (!tile_listener(gpu_address, page.cpu_address, page.size) && strict) {
                    return false;
                }
            }
        }
        listeners.insert_or_assign(owner, Listeners{std::move(listener), std::move(unmap_listener),
                                                    std::move(release_listener),
                                                    std::move(sparse_listener),
                                                    std::move(back_listener),
                                                    std::move(tile_listener)});
        return true;
    }

    void RemoveListener(const void* owner) {
        std::scoped_lock lk{mutex};
        listeners.erase(owner);
    }

    struct SavedMapping {
        u64 gpu_address;
        u64 cpu_address;
        u64 size;
    };
    std::vector<SavedMapping> SnapshotMappings() {
        std::scoped_lock lk{mutex};
        std::vector<SavedMapping> out;
        out.reserve(mappings.size());
        for (const auto& m : mappings) {
            out.push_back({m.gpu_address, m.cpu_address, m.size});
        }
        return out;
    }
    bool HasSparseRegions() {
        std::scoped_lock lk{mutex};
        return !sparse_regions.empty();
    }
    struct SavedSparseRegion {
        u64 gpu_address;
        u64 size;
    };
    struct SavedSparsePage {
        u64 gpu_address;
        u64 cpu_address;
        u64 size;
        u8 back;
        u8 reserved[7];
    };
    void SnapshotSparse(std::vector<SavedSparseRegion>& regions,
                        std::vector<SavedSparsePage>& pages) {
        std::scoped_lock lk{mutex};
        regions.clear();
        pages.clear();
        for (const auto& [gpu_address, size] : sparse_regions) {
            regions.push_back({gpu_address, size});
        }
        for (const auto& [gpu_address, page] : sparse_pages) {
            pages.push_back({gpu_address, page.cpu_address, page.size, page.back ? u8{1} : u8{0}, {}});
        }
    }
    bool RestoreMappings(const std::vector<SavedMapping>& saved,
                         const std::vector<SavedSparseRegion>& saved_regions = {},
                         const std::vector<SavedSparsePage>& saved_pages = {}) {
        std::scoped_lock lk{mutex};
        if (!mappings.empty() || !sparse_regions.empty() || !sparse_pages.empty() ||
            !listeners.empty()) {
            return false;
        }
        for (const auto& m : saved) {
            mappings.push_back({m.gpu_address, m.cpu_address, m.size});
        }
        for (const auto& r : saved_regions) {
            sparse_regions[r.gpu_address] = r.size;
        }
        for (const auto& p : saved_pages) {
            sparse_pages[p.gpu_address] = {p.cpu_address, p.size, p.back != 0};
        }
        return true;
    }
    [[nodiscard]] bool HasSaveStateError(std::string& reason) {
        std::scoped_lock lk{mutex};
        if (!unsaveable) {
            return false;
        }
        reason = unsaveable_reason;
        return true;
    }
    bool IsPristine() {
        std::scoped_lock lk{mutex};
        return mappings.empty() && sparse_regions.empty() && sparse_pages.empty() &&
               listeners.empty() && !unsaveable;
    }

    void Reset() {
        {
            std::scoped_lock lk{device_mutex};
            device_ranges.clear();
            shared_ranges.clear();
        }
        std::scoped_lock lk{mutex};
        mappings.clear();
        sparse_regions.clear();
        sparse_pages.clear();
        unsaveable = false;
        unsaveable_reason.clear();
    }

    u64 AcquireDeviceRange(size_t asid, u64 cpu_address, u64 size,
                           const std::function<u64()>& allocate) {
        std::scoped_lock lk{device_mutex};
        const SharedRangeKey key{asid, cpu_address, size};
        if (const auto it = shared_ranges.find(key); it != shared_ranges.end()) {
            ++it->second.references;
            return it->second.device_address;
        }
        const u64 device_address = allocate();
        if (device_address != 0) {
            shared_ranges.emplace(key, SharedRange{device_address, 1});
        }
        return device_address;
    }

    bool ReleaseDeviceRange(size_t asid, u64 cpu_address, u64 size) {
        std::scoped_lock lk{device_mutex};
        const auto it = shared_ranges.find(SharedRangeKey{asid, cpu_address, size});
        if (it == shared_ranges.end() || --it->second.references != 0) {
            return false;
        }
        const u64 freed_address = it->second.device_address;
        shared_ranges.erase(it);
        if (const auto dev = device_ranges.find(cpu_address);
            dev != device_ranges.end() && dev->second.second == freed_address) {
            device_ranges.erase(dev);
        }
        return true;
    }

    void ForgetDeviceRanges(size_t asid) {
        std::scoped_lock lk{device_mutex};
        std::erase_if(shared_ranges, [asid](const auto& entry) { return entry.first.asid == asid; });
    }

    void ForgetDeviceRange(u64 cpu_address, u64 device_address) {
        std::scoped_lock lk{device_mutex};
        if (const auto dev = device_ranges.find(cpu_address);
            dev != device_ranges.end() && dev->second.second == device_address) {
            device_ranges.erase(dev);
        }
    }

    void RecordDeviceRange(u64 cpu_address, u64 size, u64 device_address) {
        std::scoped_lock lk{device_mutex};
        device_ranges[cpu_address] = {size, device_address};
    }

    std::optional<u64> DeviceAddressOf(u64 cpu_address, u64 size = 1) {
        std::scoped_lock lk{device_mutex};
        if (size == 0) {
            return std::nullopt;
        }
        auto it = device_ranges.upper_bound(cpu_address);
        while (it != device_ranges.begin()) {
            --it;
            const auto& [start, range] = *it;
            const u64 offset = cpu_address - start;
            if (offset < range.first && size <= range.first - offset) {
                return range.second + offset;
            }
        }
        return std::nullopt;
    }

private:
    std::mutex device_mutex;
    std::map<u64, std::pair<u64, u64>> device_ranges;

    struct SharedRangeKey {
        size_t asid;
        u64 cpu_address;
        u64 size;
        auto operator<=>(const SharedRangeKey&) const = default;
    };
    struct SharedRange {
        u64 device_address;
        u32 references;
    };
    std::map<SharedRangeKey, SharedRange> shared_ranges;

    struct Mapping {
        u64 gpu_address;
        u64 cpu_address;
        u64 size;
    };

    struct Listeners {
        Listener map;
        UnmapListener unmap;
        ReleaseListener release;
        SparseListener sparse;
        BackListener back;
        TileListener tile;
    };

    void TrimMappings(u64 gpu_address, u64 size) {
        const u64 end = gpu_address + size;
        std::vector<Mapping> kept;
        kept.reserve(mappings.size() + 1);
        for (const auto& m : mappings) {
            const u64 m_end = m.gpu_address + m.size;
            if (m_end <= gpu_address || m.gpu_address >= end) {
                kept.push_back(m);
                continue;
            }
            if (m.gpu_address < gpu_address) {
                kept.push_back({m.gpu_address, m.cpu_address, gpu_address - m.gpu_address});
            }
            if (m_end > end) {
                kept.push_back({end, m.cpu_address + (end - m.gpu_address), m_end - end});
            }
        }
        mappings = std::move(kept);
    }

    std::mutex mutex;
    std::vector<Mapping> mappings;
    std::map<u64, u64> sparse_regions;
    struct SparsePage {
        u64 cpu_address;
        u64 size;
        bool back;
    };
    std::map<u64, SparsePage> sparse_pages;

    void TrimSparsePages(u64 gpu_address, u64 size) {
        if (size == 0 || sparse_pages.empty()) {
            return;
        }
        const u64 end = gpu_address + size;
        auto it = sparse_pages.lower_bound(gpu_address);
        if (it != sparse_pages.begin()) {
            const auto prev = std::prev(it);
            if (prev->first + prev->second.size > gpu_address) {
                it = prev;
            }
        }
        while (it != sparse_pages.end() && it->first < end) {
            const u64 start = it->first;
            const SparsePage page = it->second;
            const u64 page_end = start + page.size;
            it = sparse_pages.erase(it);
            if (start < gpu_address) {
                sparse_pages[start] = {page.cpu_address, gpu_address - start, page.back};
            }
            if (page_end > end) {
                sparse_pages[end] = {page.cpu_address + (end - start), page_end - end, page.back};
                break;
            }
        }
    }
    void MarkUnsaveableLocked(std::string reason) {
        if (unsaveable) {
            return;
        }
        unsaveable = true;
        unsaveable_reason = std::move(reason);
        LOG_WARNING(Service_NVDRV,
                    "Save states: GPU memory registry diverged from a listener ({}); saving is "
                    "refused until reset",
                    unsaveable_reason);
    }

    std::map<const void*, Listeners> listeners;
    bool unsaveable{false};
    std::string unsaveable_reason;
};

class nx2_stub_device final : public nvdevice {
public:
    explicit nx2_stub_device(Core::System& system_, std::string name_)
        : nvdevice{system_}, name{std::move(name_)} {}

    NvResult Ioctl1(DeviceFD fd, Ioctl command, std::span<const u8> input,
                    std::span<u8> output) override {
        return Stub(fd, command, input, output, {});
    }
    NvResult Ioctl2(DeviceFD fd, Ioctl command, std::span<const u8> input,
                    std::span<const u8> inline_input, std::span<u8> output) override {
        return Stub(fd, command, input, output, {});
    }
    NvResult Ioctl3(DeviceFD fd, Ioctl command, std::span<const u8> input, std::span<u8> output,
                    std::span<u8> inline_output) override {
        return Stub(fd, command, input, output, inline_output);
    }

    void OnOpen(NvCore::SessionId session_id, DeviceFD fd) override {
        LOG_WARNING(Service_NVDRV, "(STUBBED) {} opened as fd {}", name, fd);
    }
    void OnClose(DeviceFD fd) override {}

private:
    NvResult Stub(DeviceFD fd, Ioctl command, std::span<const u8> input, std::span<u8> output,
                  std::span<u8> inline_output) {
        LOG_WARNING(Service_NVDRV, "(STUBBED) {} fd={} ioctl={:08X} group={:01X} command={:02X} in={:#x}",
                    name, fd, command.raw, command.group, command.cmd, input.size());
        std::fill(output.begin(), output.end(), u8{0});
        std::copy_n(input.begin(), std::min(input.size(), output.size()), output.begin());
        std::fill(inline_output.begin(), inline_output.end(), u8{0});
        return NvResult::Success;
    }

    std::string name;
};

}
