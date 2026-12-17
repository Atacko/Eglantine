// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#endif

#include "common/literals.h"
#include "common/logging.h"
#include "common/zstd_compression.h"
#include "core/core.h"
#include "core/hle/kernel/k_memory_block.h"
#include "core/hle/kernel/k_process.h"
#include "core/memory.h"
#include "core/savestate/process_memory.h"

namespace Core::SaveState::ProcessMemory {

namespace {

using Common::SaveState::Archive;
using namespace Common::Literals;

constexpr size_t ChunkSize = 1_MiB;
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
    if (!True(info.GetState() & Kernel::KMemoryState::FlagMapped)) {
        return false;
    }
    return True(info.GetPermission() & Kernel::KMemoryPermission::UserRead);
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

/// Writes zeros to [address, address + size) except on host pages that were never touched: those
/// read as zero already, and writing them would make the OS back them with physical memory (a
/// mostly empty 12 GB address space would then be committed in full).
void ZeroBlock(Core::Memory::Memory& memory, u64 address, size_t size, std::vector<u8>& zeros) {
    constexpr u64 PageSize = 0x1000;
    for (u64 page = address; page < address + size; page += PageSize) {
        const size_t length = static_cast<size_t>(std::min<u64>(PageSize, address + size - page));
#ifdef _WIN32
        if (u8* const pointer = memory.GetPointerSilent(page); pointer != nullptr) {
            PSAPI_WORKING_SET_EX_INFORMATION info{};
            info.VirtualAddress = pointer;
            if (K32QueryWorkingSetEx(GetCurrentProcess(), &info, sizeof(info)) &&
                info.VirtualAttributes.Valid == 0) {
                continue;
            }
        }
#endif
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
    // is downloaded first.
    std::vector<u8> chunk(ChunkSize);
    u64 saved_bytes = 0;
    u64 zero_bytes = 0;
    for (const auto& block : blocks) {
        for (u64 offset = 0; offset < block.size; offset += ChunkSize) {
            const size_t size = static_cast<size_t>(std::min<u64>(ChunkSize, block.size - offset));
            const std::span<u8> data{chunk.data(), size};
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
    LOG_INFO(Core, "Save state: {} memory blocks, {} MiB data, {} MiB zero", blocks.size(),
             saved_bytes >> 20, zero_bytes >> 20);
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
                    ZeroBlock(memory, block.address + offset, size, chunk);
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
    return ar.Ok() ? Result::Success : Result::Corrupt;
}

} // namespace Core::SaveState::ProcessMemory
