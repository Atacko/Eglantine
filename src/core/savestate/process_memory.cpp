// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <atomic>
#include <thread>
#include <utility>
#include <vector>

#include "common/alignment.h"
#include "common/literals.h"
#include "common/logging.h"
#include "common/scope_exit.h"
#include "common/zstd_compression.h"
#include "core/core.h"
#include "core/device_memory.h"
#include "core/hle/kernel/k_memory_block.h"
#include "core/hle/kernel/k_process.h"
#include "core/memory.h"
#include "core/savestate/exception_boundary.h"
#include "core/savestate/page_table_state.h"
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
    if (chunks.empty()) {
        return true;
    }
    const unsigned max_workers = std::clamp(std::thread::hardware_concurrency(), 1u, 8u);
    const unsigned workers = static_cast<unsigned>(std::min<size_t>(max_workers, chunks.size()));
    std::atomic<size_t> next{0};
    std::atomic<bool> ok{true};
    std::vector<std::vector<u8>> buffers(workers);
    for (auto& buffer : buffers) {
        buffer.resize(ChunkSize);
    }
    const auto work = [&](std::vector<u8>& buffer) {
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
            auto thread = TryStartWorker([&work, &buffer = buffers[t]] { work(buffer); });
            if (!thread) {
                LOG_WARNING(Core, "Save state: decompression worker {} did not start; the "
                                  "remaining chunks run on fewer threads", t);
                break;
            }
            threads.push_back(std::move(*thread));
        }
        work(buffers[0]);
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
    return True(info.GetState() & Kernel::KMemoryState::FlagMapped);
}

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

bool ZeroBlock(Core::System& system, Core::Memory::Memory& memory, u64 address, size_t size,
               std::vector<u8>& zeros) {
    constexpr u64 PageSize = 0x1000;
    if (IsUntouched(system, memory, address, size)) {
        memory.NotifyGpuOfWrite(address, size);
        return true;
    }
    for (u64 page = address; page < address + size; page += PageSize) {
        const size_t length = static_cast<size_t>(std::min<u64>(PageSize, address + size - page));
        if (IsUntouched(system, memory, page, length)) {
            memory.NotifyGpuOfWrite(page, length);
            continue;
        }
        if (!memory.WriteBlock(page, zeros.data(), length)) {
            return false;
        }
    }
    return true;
}

Result ValidateBlocksAgainstSnapshot(std::span<const BlockHeader> blocks) {
    if (!PageTableState::HasValidatedMemoryBlocks()) {
        LOG_ERROR(Core, "Save state: process memory validated without page-table snapshot");
        return Result::MissingSection;
    }
    const auto expected = PageTableState::GetValidatedMemoryBlocks();
    u64 prev_end = 0;
    for (size_t i = 0; i < blocks.size(); ++i) {
        const auto& block = blocks[i];
        if (block.size == 0 || !Common::IsAligned(block.address, Kernel::PageSize) ||
            !Common::IsAligned(block.size, Kernel::PageSize) ||
            block.address + block.size < block.address || (i > 0 && block.address < prev_end)) {
            LOG_ERROR(Core, "Save state: invalid PMEM block {:#x}+{:#x}", block.address,
                      block.size);
            return Result::Corrupt;
        }
        prev_end = block.address + block.size;
    }
    if (blocks.size() != expected.size()) {
        LOG_ERROR(Core, "Save state: PMEM block count {} does not match PMAP ({})", blocks.size(),
                  expected.size());
        return Result::Corrupt;
    }
    for (size_t i = 0; i < blocks.size(); ++i) {
        if (blocks[i].address != expected[i].address || blocks[i].size != expected[i].size ||
            blocks[i].svc_state != expected[i].svc_state ||
            blocks[i].permission != expected[i].permission) {
            LOG_ERROR(Core,
                      "Save state: PMEM block {:#x}+{:#x} (state={}, perm={}) does not match "
                      "PMAP {:#x}+{:#x} (state={}, perm={})",
                      blocks[i].address, blocks[i].size, blocks[i].svc_state, blocks[i].permission,
                      expected[i].address, expected[i].size, expected[i].svc_state,
                      expected[i].permission);
            return Result::Corrupt;
        }
    }
    return Result::Success;
}

}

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

    if (const Result pmap_valid = ValidateBlocksAgainstSnapshot(blocks);
        pmap_valid != Result::Success) {
        return pmap_valid;
    }

    if (ctx.phase == LoadPhase::Apply) {
        for (const auto& block : blocks) {
            Kernel::KMemoryInfo info{};
            Kernel::Svc::PageInfo page_info{};
            if (block.size == 0 || block.address + block.size < block.address ||
                process->GetPageTable().QueryInfo(&info, &page_info, block.address).IsError() ||
                !ShouldSave(info) || info.GetAddress() > block.address ||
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
                    if (!ZeroBlock(system, memory, block.address + offset, size, chunk)) {
                        LOG_ERROR(Core, "Save state: failed to zero block {:#x}+{:#x}",
                                  block.address + offset, size);
                        return Result::ApplyFailed;
                    }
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
            if (!memory.WriteBlock(block.address + offset, data.data(), size)) {
                LOG_ERROR(Core, "Save state: failed to write block {:#x}+{:#x}",
                          block.address + offset, size);
                return Result::ApplyFailed;
            }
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

}
