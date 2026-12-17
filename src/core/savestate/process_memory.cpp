// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>

#include "common/literals.h"
#include "common/logging.h"
#include "common/scope_exit.h"
#include "common/zstd_compression.h"
#include "core/core.h"
#include "core/device_memory.h"
#include "core/hle/kernel/k_memory_block.h"
#include "core/hle/kernel/k_process.h"
#include "core/memory.h"
#include "core/savestate/process_memory.h"
#include "video_core/savestate_channel.h"

namespace Core::SaveState::ProcessMemory {

namespace {

using Common::SaveState::Archive;
using namespace Common::Literals;

constexpr size_t ChunkSize = 1_MiB;

struct PendingChunk {
    std::span<const u8> compressed;
    size_t size;
};

bool AllChunksDecompress(std::span<const PendingChunk> chunks) {
    const unsigned workers = std::clamp(std::thread::hardware_concurrency(), 1u, 8u);
    std::atomic<size_t> next{0};
    std::atomic<bool> ok{true};
    const auto work = [&] {
        std::vector<u8> buffer(ChunkSize);
        for (size_t i = next.fetch_add(1); i < chunks.size() && ok.load(std::memory_order_relaxed);
             i = next.fetch_add(1)) {
            const std::span<u8> data{buffer.data(), chunks[i].size};
            if (Common::Compression::DecompressDataZSTD(chunks[i].compressed, data) !=
                chunks[i].size) {
                ok.store(false, std::memory_order_relaxed);
            }
        }
    };
    {
        std::vector<std::jthread> threads;
        threads.reserve(workers - 1);
        for (unsigned t = 1; t < workers; ++t) {
            threads.emplace_back(work);
        }
        work();
    }
    return ok.load();
}
constexpr s32 ChunkCompressionLevel = 1;

enum class ChunkKind : u8 {
    Zero = 0,
    Zstd = 1,
};

struct BlockHeader {
    u64 address;
    u64 size;
    u32 svc_state;
    u32 permission;
};
static_assert(std::is_trivially_copyable_v<BlockHeader>);

bool ShouldSave(const Kernel::KMemoryInfo& info) {
    const auto state = info.GetSvcState();
    if (state == Kernel::Svc::MemoryState::Free || state == Kernel::Svc::MemoryState::Io ||
        state == Kernel::Svc::MemoryState::Static ||
        state == Kernel::Svc::MemoryState::Inaccessible ||
        state == Kernel::Svc::MemoryState::Kernel) {
        return false;
    }
    // Include mapped blocks without UserRead (e.g. None); ReadBlock/WriteBlock use physical backing.
    return True(info.GetState() & Kernel::KMemoryState::FlagMapped);
}

/// Visits the blocks of the process address space in address order.
template <typename F>
bool ForEachBlock(Kernel::KProcess& process, F&& visit) {
    auto& page_table = process.GetPageTable();
    const u64 start = GetInteger(page_table.GetAddressSpaceStart());
    const u64 end = start + page_table.GetAddressSpaceSize();
    u64 address = start;
    while (address < end) {
        Kernel::KMemoryInfo info{};
        Kernel::Svc::PageInfo page_info{};
        if (page_table.QueryInfo(&info, &page_info, address).IsError() || info.GetSize() == 0) {
            return false;
        }
        if (!visit(info)) {
            return false;
        }
        const u64 next = info.GetEndAddress();
        if (next <= address) {
            return false;
        }
        address = next;
    }
    return true;
}

bool IsZero(std::span<const u8> data) {
    return std::all_of(data.begin(), data.end(), [](u8 b) { return b == 0; });
}

/// Linux: true when every page of [address, address + size) is backed by host memory that was
/// never written (HostMemory::IsBackingHole): it reads as zero, and reading or writing it would
/// make the host give it RAM. False when any page holds data, or where it can't be told.
bool IsUntouched(Core::System& system, Core::Memory::Memory& memory, u64 address, size_t size) {
#ifdef __linux__
    const auto& host = system.DeviceMemory().buffer;
    const u8* const base = host.BackingBasePointer();
    const size_t backing_size = host.BackingSize();
    constexpr u64 PageSize = 0x1000;
    size_t run_offset = 0;
    size_t run_length = 0;
    for (u64 page = address; page < address + size; page += PageSize) {
        const u8* const pointer = memory.GetPointerSilent(page);
        if (pointer == nullptr || pointer < base || pointer >= base + backing_size) {
            return false;
        }
        const size_t offset = static_cast<size_t>(pointer - base);
        const size_t length = static_cast<size_t>(std::min<u64>(PageSize, address + size - page));
        if (run_length != 0 && offset == run_offset + run_length) {
            run_length += length;
            continue;
        }
        if (run_length != 0 && !host.IsBackingHole(run_offset, run_length)) {
            return false;
        }
        run_offset = offset;
        run_length = length;
    }
    return run_length != 0 && host.IsBackingHole(run_offset, run_length);
#else
    (void)system;
    (void)memory;
    (void)address;
    (void)size;
    return false;
#endif
}

/// Writes zeros to [address, address + size) except on host pages that were never touched: those
/// read as zero already, and writing them would make the OS back them with physical memory (a
/// mostly empty 12 GB address space would then be committed in full). The GPU caches are told
/// about skipped pages as if they had been written.
void ZeroBlock(Core::System& system, Core::Memory::Memory& memory, u64 address, size_t size,
               std::vector<u8>& zeros) {
    constexpr u64 PageSize = 0x1000;
    if (IsUntouched(system, memory, address, size)) {
        memory.NotifyGpuOfWrite(address, size);
        return;
    }
    for (u64 page = address; page < address + size; page += PageSize) {
        const size_t length = static_cast<size_t>(std::min<u64>(PageSize, address + size - page));
        if (IsUntouched(system, memory, page, length)) {
            memory.NotifyGpuOfWrite(page, length);
            continue;
        }
        memory.WriteBlock(page, zeros.data(), length);
    }
}

} // namespace

Result Save(Core::System& system, Archive& ar) {
    auto* process = system.ApplicationProcess();
    if (process == nullptr) {
        return Result::NoApplication;
    }
    auto& memory = process->GetMemory();

    u64 program_id = process->GetProgramId();
    ar.Do(program_id);

    std::vector<BlockHeader> blocks;
    if (!ForEachBlock(*process, [&](const Kernel::KMemoryInfo& info) {
            if (ShouldSave(info)) {
                blocks.push_back({info.GetAddress(), info.GetSize(),
                                  static_cast<u32>(info.GetSvcState()),
                                  static_cast<u32>(info.GetPermission())});
            }
            return true;
        })) {
        return Result::Corrupt;
    }
    ar.Do(blocks);

    // ReadBlock (not ReadBlockUnsafe) so that data the GPU wrote and still holds in host caches
    // is downloaded first, without the marks a guest read would leave on those caches.
    Tegra::SaveState::g_snapshot_reads.store(true, std::memory_order_relaxed);
    SCOPE_EXIT {
        Tegra::SaveState::g_snapshot_reads.store(false, std::memory_order_relaxed);
    };
    std::vector<u8> chunk(ChunkSize);
    u64 saved_bytes = 0;
    u64 zero_bytes = 0;
    u64 untouched_bytes = 0;
    for (const auto& block : blocks) {
        for (u64 offset = 0; offset < block.size; offset += ChunkSize) {
            const size_t size = static_cast<size_t>(std::min<u64>(ChunkSize, block.size - offset));
            const std::span<u8> data{chunk.data(), size};
            // Memory never written is zero: reading it would only make the host give it RAM
            // (on Linux, for the whole untouched part of the address space). GPU writes still
            // held in host caches go to guest memory first.
#ifdef __linux__
            memory.DownloadGpuWrites(block.address + offset, size);
            if (IsUntouched(system, memory, block.address + offset, size)) {
                ChunkKind kind = ChunkKind::Zero;
                ar.Do(kind);
                zero_bytes += size;
                untouched_bytes += size;
                continue;
            }
#endif
            memory.ReadBlock(block.address + offset, data.data(), size);
            if (IsZero(data)) {
                ChunkKind kind = ChunkKind::Zero;
                ar.Do(kind);
                zero_bytes += size;
                continue;
            }
            const std::vector<u8> compressed = Common::Compression::CompressDataZSTD(
                data.data(), data.size(), ChunkCompressionLevel);
            if (compressed.empty()) {
                return Result::Corrupt;
            }
            ChunkKind kind = ChunkKind::Zstd;
            u32 compressed_size = static_cast<u32>(compressed.size());
            ar.Do(kind);
            ar.Do(compressed_size);
            ar.WriteSpan(compressed);
            saved_bytes += size;
        }
    }
    LOG_INFO(Core, "Save state: {} memory blocks, {} MiB data, {} MiB zero ({} MiB never written)",
             blocks.size(), saved_bytes >> 20, zero_bytes >> 20, untouched_bytes >> 20);
    return ar.Ok() ? Result::Success : Result::Corrupt;
}

Result Load(Core::System& system, Archive& ar, u32 version, const LoadContext& ctx) {
    (void)version;
    auto* process = system.ApplicationProcess();
    if (process == nullptr) {
        return Result::NoApplication;
    }
    auto& memory = process->GetMemory();

    u64 program_id = 0;
    ar.Do(program_id);
    std::vector<BlockHeader> blocks;
    ar.Do(blocks);
    if (!ar.Ok()) {
        return Result::Corrupt;
    }
    if (program_id != process->GetProgramId()) {
        return Result::ProgramMismatch;
    }

    if (ctx.phase == LoadPhase::Apply) {
        // The saved blocks must exist with the same state. The page table section runs first and
        // rebuilds the layout in its own Apply, so the check belongs here, after it, not in
        // Validate (where the current layout may still be the one it is about to change).
        for (const auto& block : blocks) {
            Kernel::KMemoryInfo info{};
            Kernel::Svc::PageInfo page_info{};
            if (process->GetPageTable().QueryInfo(&info, &page_info, block.address).IsError() ||
                info.GetAddress() > block.address ||
                info.GetEndAddress() < block.address + block.size ||
                static_cast<u32>(info.GetSvcState()) != block.svc_state) {
                LOG_ERROR(Core, "Save state: block {:#x}+{:#x} no longer matches the process",
                          block.address, block.size);
                return Result::LayoutMismatch;
            }
        }
    }

    std::vector<u8> chunk(ChunkSize);
    std::vector<PendingChunk> pending;
    for (const auto& block : blocks) {
        for (u64 offset = 0; offset < block.size; offset += ChunkSize) {
            const size_t size = static_cast<size_t>(std::min<u64>(ChunkSize, block.size - offset));
            ChunkKind kind{};
            ar.Do(kind);
            if (!ar.Ok()) {
                return Result::Corrupt;
            }
            if (kind == ChunkKind::Zero) {
                if (ctx.phase == LoadPhase::Apply) {
                    std::fill_n(chunk.data(), size, u8{0});
                    ZeroBlock(system, memory, block.address + offset, size, chunk);
                }
                continue;
            }
            if (kind != ChunkKind::Zstd) {
                return Result::Corrupt;
            }
            u32 compressed_size = 0;
            ar.Do(compressed_size);
            const auto compressed = ar.ReadSpan(compressed_size);
            if (!ar.Ok()) {
                return Result::Corrupt;
            }
            if (ctx.phase == LoadPhase::Validate) {
                pending.push_back({compressed, size});
                continue;
            }
            const std::span<u8> data{chunk.data(), size};
            if (Common::Compression::DecompressDataZSTD(compressed, data) != size) {
                return Result::Corrupt;
            }
            // WriteBlock invalidates the GPU caches over the range.
            memory.WriteBlock(block.address + offset, data.data(), size);
        }
    }
    if (!ar.Ok()) {
        return Result::Corrupt;
    }
    if (ctx.phase == LoadPhase::Validate && !AllChunksDecompress(pending)) {
        return Result::Corrupt;
    }
    return Result::Success;
}

} // namespace Core::SaveState::ProcessMemory
