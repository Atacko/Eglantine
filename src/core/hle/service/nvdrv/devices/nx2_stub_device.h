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
    using Listener = std::function<void(u64 gpu_address, u64 cpu_address, u64 size)>;
    using UnmapListener = std::function<void(u64 gpu_address, u64 size)>;
    using ReleaseListener = std::function<void(u64 cpu_address, u64 size)>;
    using SparseListener = std::function<void(u64 gpu_address, u64 size, bool create)>;
    using BackListener = std::function<void(u64 gpu_address, u64 cpu_address, u64 size)>;
    using TileListener = std::function<void(u64 gpu_address, u64 cpu_address, u64 size)>;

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
            listener.map(gpu_address, cpu_address, size);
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
            if (listener.sparse) {
                listener.sparse(gpu_address, size, true);
            }
        }
    }

    void DestroySparse(u64 gpu_address, u64 size) {
        std::scoped_lock lk{mutex};
        sparse_regions.erase(gpu_address);
        for (auto& [owner, listener] : listeners) {
            if (listener.sparse) {
                listener.sparse(gpu_address, size, false);
            }
        }
    }

    void BackSparse(u64 gpu_address, u64 cpu_address, u64 size) {
        std::scoped_lock lk{mutex};
        for (auto& [owner, listener] : listeners) {
            if (listener.back) {
                listener.back(gpu_address, cpu_address, size);
            }
        }
    }

    void MapSparseTile(u64 gpu_address, u64 cpu_address, u64 size) {
        std::scoped_lock lk{mutex};
        for (auto& [owner, listener] : listeners) {
            if (listener.tile) {
                listener.tile(gpu_address, cpu_address, size);
            }
        }
    }

    void AddListener(const void* owner, Listener listener, UnmapListener unmap_listener,
                     ReleaseListener release_listener = {}, SparseListener sparse_listener = {},
                     BackListener back_listener = {}, TileListener tile_listener = {}) {
        std::scoped_lock lk{mutex};
        for (const auto& m : mappings) {
            listener(m.gpu_address, m.cpu_address, m.size);
        }
        if (sparse_listener) {
            for (const auto& [gpu_address, size] : sparse_regions) {
                sparse_listener(gpu_address, size, true);
            }
        }
        listeners.insert_or_assign(owner, Listeners{std::move(listener), std::move(unmap_listener),
                                                    std::move(release_listener),
                                                    std::move(sparse_listener),
                                                    std::move(back_listener),
                                                    std::move(tile_listener)});
    }

    void RemoveListener(const void* owner) {
        std::scoped_lock lk{mutex};
        listeners.erase(owner);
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
        shared_ranges.erase(it);
        return true;
    }

    void ForgetDeviceRanges(size_t asid) {
        std::scoped_lock lk{device_mutex};
        std::erase_if(shared_ranges, [asid](const auto& entry) { return entry.first.asid == asid; });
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
    std::map<const void*, Listeners> listeners;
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
