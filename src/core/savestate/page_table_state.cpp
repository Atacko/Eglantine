// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <fmt/format.h>

#include "common/alignment.h"
#include "common/common_funcs.h"
#include "common/logging.h"
#include "common/scope_exit.h"
#include "core/core.h"
#include "core/hle/kernel/k_memory_block.h"
#include "core/hle/kernel/k_page_group.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/kernel/k_process_page_table.h"
#include "core/hle/kernel/k_thread.h"
#include "core/hle/kernel/k_typed_address.h"
#include "core/hle/kernel/kernel.h"
#include "core/hle/kernel/memory_types.h"
#include "core/hle/kernel/svc_types.h"
#include "core/loader/loader.h"
#include "core/savestate/page_table_state.h"

namespace Core::SaveState::PageTableState {

namespace {

using Common::SaveState::Archive;
using Kernel::KMemoryAttribute;
using Kernel::KMemoryBlockDisableMergeAttribute;
using Kernel::KMemoryInfo;
using Kernel::KMemoryPermission;
using Kernel::KMemoryState;
using Kernel::KPageGroup;
using Kernel::KProcess;
using Kernel::KProcessAddress;
using Kernel::KProcessPageTable;
using Kernel::PageBits;
using Kernel::PageSize;
namespace Svc = Kernel::Svc;

constexpr KMemoryAttribute MutableAttributes =
    KMemoryAttribute::Uncached | KMemoryAttribute::GpuAccessible;
constexpr KMemoryAttribute ImmutableLockAttributes =
    KMemoryAttribute::IpcLocked | KMemoryAttribute::DeviceShared;

struct RegionLayout {
    u64 program_id{};
    u64 address_space_start{};
    u64 address_space_size{};
    u64 heap_region_start{};
    u64 heap_region_size{};
    u64 current_heap_size{};
    u64 max_heap_size{};
    u64 alias_region_start{};
    u64 alias_region_size{};
    u64 alias_region_extra_size{};
    u64 stack_region_start{};
    u64 stack_region_size{};
    u64 kernel_map_region_start{};
    u64 kernel_map_region_size{};
    u64 code_region_start{};
    u64 code_region_size{};
    u64 alias_code_region_start{};
    u64 alias_code_region_size{};
    u64 code_entry_point{};
    u32 address_space_width{};
    u32 allocate_option{};
};
static_assert(sizeof(RegionLayout) == 160);
static_assert(std::is_trivially_copyable_v<RegionLayout>);

struct CodeModule {
    u64 base{};
    std::string name;

    bool operator==(const CodeModule&) const = default;
};

struct PhysRun {
    u64 phys_addr{};
    u64 size{};
};
static_assert(sizeof(PhysRun) == 16);
static_assert(std::is_trivially_copyable_v<PhysRun>);

struct SavedBlock {
    u64 address{};
    u64 size{};
    u32 state{};
    u32 phys_run_start{};
    u32 phys_run_count{};
    u16 ipc_lock_count{};
    u16 ipc_disable_merge_count{};
    u16 device_use_count{};
    u16 device_disable_merge_left_count{};
    u16 device_disable_merge_right_count{};
    u8 permission{};
    u8 original_permission{};
    u8 attribute{};
    u8 disable_merge_attribute{};
    u16 reserved0{};
    u32 reserved1{};

    [[nodiscard]] u64 EndAddress() const {
        return address + size;
    }
    [[nodiscard]] KMemoryState MemoryState() const {
        return static_cast<KMemoryState>(state);
    }
    [[nodiscard]] Svc::MemoryState SvcState() const {
        return static_cast<Svc::MemoryState>(state & static_cast<u32>(KMemoryState::Mask));
    }
    [[nodiscard]] KMemoryPermission Permission() const {
        return static_cast<KMemoryPermission>(permission);
    }
    [[nodiscard]] KMemoryPermission OriginalPermission() const {
        return static_cast<KMemoryPermission>(original_permission);
    }
    [[nodiscard]] KMemoryAttribute Attribute() const {
        return static_cast<KMemoryAttribute>(attribute);
    }
};
static_assert(sizeof(SavedBlock) == 48);
static_assert(std::is_trivially_copyable_v<SavedBlock>);

struct Snapshot {
    RegionLayout layout{};
    std::vector<CodeModule> code_modules;
    std::vector<SavedBlock> blocks;
    std::vector<PhysRun> phys_runs;
};

struct AliasMatch {
    bool matched{};
    u64 src_address{};
    size_t src_block_index{};
};

struct LockedRun {
    u64 phys_start{};
    u64 phys_end{};
    u64 va_start{};
    size_t block_index{};
};

struct ResolutionPlan {
    std::vector<AliasMatch> saved_aliases;
    std::vector<bool> saved_src_claimed;
    std::vector<AliasMatch> current_aliases;
    std::vector<bool> current_src_claimed;
    std::optional<size_t> main_stack_saved_idx;
    std::optional<size_t> main_stack_current_idx;
};

struct AddressInterval {
    u64 start{};
    u64 end{};

    bool operator==(const AddressInterval&) const = default;
};

std::mutex g_shared_handoff_mutex;
std::vector<PendingSharedBlock> g_pending_shared_blocks;
std::vector<ValidatedMemoryBlock> g_validated_memory_blocks;
bool g_has_validated_memory_blocks = false;

bool ShouldSaveBlock(const SavedBlock& blk) {
    const auto state = blk.SvcState();
    if (state == Svc::MemoryState::Free || state == Svc::MemoryState::Io ||
        state == Svc::MemoryState::Static || state == Svc::MemoryState::Inaccessible ||
        state == Svc::MemoryState::Kernel) {
        return false;
    }
    return True(blk.MemoryState() & KMemoryState::FlagMapped);
}

std::string_view MemoryStateName(KMemoryState state) {
    switch (static_cast<Svc::MemoryState>(state & KMemoryState::Mask)) {
    case Svc::MemoryState::Free:
        return "Free";
    case Svc::MemoryState::Io:
        return True(state & KMemoryState::FlagMapped) ? "IoMemory" : "IoRegister";
    case Svc::MemoryState::Static:
        return "Static";
    case Svc::MemoryState::Code:
        return "Code";
    case Svc::MemoryState::CodeData:
        return "CodeData";
    case Svc::MemoryState::Normal:
        return "Normal";
    case Svc::MemoryState::Shared:
        return "Shared";
    case Svc::MemoryState::Alias:
        return "Alias";
    case Svc::MemoryState::AliasCode:
        return "AliasCode";
    case Svc::MemoryState::AliasCodeData:
        return "AliasCodeData";
    case Svc::MemoryState::Ipc:
        return "Ipc";
    case Svc::MemoryState::Stack:
        return "Stack";
    case Svc::MemoryState::ThreadLocal:
        return "ThreadLocal";
    case Svc::MemoryState::Transferred:
        return "Transferred";
    case Svc::MemoryState::SharedTransferred:
        return "SharedTransferred";
    case Svc::MemoryState::SharedCode:
        return "SharedCode";
    case Svc::MemoryState::Inaccessible:
        return "Inaccessible";
    case Svc::MemoryState::NonSecureIpc:
        return "NonSecureIpc";
    case Svc::MemoryState::NonDeviceIpc:
        return "NonDeviceIpc";
    case Svc::MemoryState::Kernel:
        return "Kernel";
    case Svc::MemoryState::GeneratedCode:
        return "GeneratedCode";
    case Svc::MemoryState::CodeOut:
        return "CodeOut";
    case Svc::MemoryState::Coverage:
        return "Coverage";
    case Svc::MemoryState::Insecure:
        return "Insecure";
    }
    return "Unknown";
}

bool IsBlockMapped(KMemoryState state) {
    return True(state & KMemoryState::FlagMapped) || state == KMemoryState::ThreadLocal;
}

std::optional<Svc::MemoryPermission> ToSvcPermission(KMemoryPermission perm) {
    const auto svc_perm = static_cast<Svc::MemoryPermission>(perm & KMemoryPermission::UserMask);
    switch (svc_perm) {
    case Svc::MemoryPermission::None:
    case Svc::MemoryPermission::Read:
    case Svc::MemoryPermission::ReadWrite:
    case Svc::MemoryPermission::ReadExecute:
        if (perm == Kernel::ConvertToKMemoryPermission(svc_perm)) {
            return svc_perm;
        }
        return std::nullopt;
    default:
        return std::nullopt;
    }
}

bool BlocksMatchIdentically(const SavedBlock& a, const SavedBlock& b) {
    return a.address == b.address && a.size == b.size && a.state == b.state &&
           a.permission == b.permission && a.original_permission == b.original_permission &&
           a.attribute == b.attribute && a.ipc_lock_count == b.ipc_lock_count &&
           a.device_use_count == b.device_use_count;
}

std::optional<size_t> FindIdenticalBlockIndex(const Snapshot& target, const SavedBlock& needle) {
    const auto it = std::lower_bound(
        target.blocks.begin(), target.blocks.end(), needle.address,
        [](const SavedBlock& blk, u64 addr) { return blk.address < addr; });
    if (it != target.blocks.end() && BlocksMatchIdentically(*it, needle)) {
        return static_cast<size_t>(it - target.blocks.begin());
    }
    return std::nullopt;
}

bool HasIdenticalBlock(const Snapshot& target, const SavedBlock& needle) {
    return FindIdenticalBlockIndex(target, needle).has_value();
}

bool PhysicalRunsMatch(const Snapshot& a, const SavedBlock& ab, const Snapshot& b,
                       const SavedBlock& bb) {
    if (ab.phys_run_count == 0 || ab.phys_run_count != bb.phys_run_count) {
        return false;
    }
    for (u32 r = 0; r < ab.phys_run_count; ++r) {
        const auto& ar = a.phys_runs[ab.phys_run_start + r];
        const auto& br = b.phys_runs[bb.phys_run_start + r];
        if (ar.phys_addr != br.phys_addr || ar.size != br.size) {
            return false;
        }
    }
    return true;
}

bool TransferSourcesMatch(const Snapshot& saved, const ResolutionPlan& plan, size_t saved_idx,
                          const Snapshot& current, size_t current_idx) {
    const auto& sav_alias = plan.saved_aliases[saved_idx];
    const auto& cur_alias = plan.current_aliases[current_idx];
    if (sav_alias.matched != cur_alias.matched) {
        return false;
    }
    if (sav_alias.matched) {
        return sav_alias.src_address == cur_alias.src_address &&
               saved.blocks[sav_alias.src_block_index].Permission() ==
                   current.blocks[cur_alias.src_block_index].Permission();
    }
    return PhysicalRunsMatch(saved, saved.blocks[saved_idx], current, current.blocks[current_idx]);
}

bool OverlappingCurrentHasPermissionLockMismatch(const Snapshot& current,
                                                 const SavedBlock& saved_blk) {
    auto it = std::upper_bound(
        current.blocks.begin(), current.blocks.end(), saved_blk.address,
        [](u64 addr, const SavedBlock& blk) { return addr < blk.EndAddress(); });
    for (; it != current.blocks.end() && it->address < saved_blk.EndAddress(); ++it) {
        if (False(it->Attribute() & KMemoryAttribute::PermissionLocked)) {
            continue;
        }
        const bool saved_has_lock = True(saved_blk.Attribute() & KMemoryAttribute::PermissionLocked);
        if (!saved_has_lock || it->permission != saved_blk.permission ||
            it->state != saved_blk.state) {
            return true;
        }
    }
    return false;
}

void RecordUnsupported(std::vector<UnsupportedBlock>& out, const SavedBlock& blk,
                       std::string reason) {
    out.push_back(UnsupportedBlock{
        .address = blk.address,
        .size = blk.size,
        .state = blk.MemoryState(),
        .permission = blk.Permission(),
        .attribute = blk.Attribute(),
        .ipc_lock_count = blk.ipc_lock_count,
        .device_use_count = blk.device_use_count,
        .reason = std::move(reason),
    });
}

void AppendPhysicalRuns(KProcessPageTable& page_table, const KMemoryInfo& info,
                        std::vector<PhysRun>& out_runs, u32& out_start, u32& out_count) {
    out_start = static_cast<u32>(out_runs.size());
    out_count = 0;

    if (!IsBlockMapped(info.GetState())) {
        return;
    }

    const auto& impl = page_table.GetImpl();
    const u64 begin = info.GetAddress();
    const u64 end = info.GetEndAddress();
    for (u64 va = begin; va < end; va += PageSize) {
        const u64 page_index = va >> PageBits;
        if (page_index >= impl.entries.size() || impl.entries[page_index].Pointer(true) == 0) {
            continue;
        }
        Kernel::KPhysicalAddress pa{};
        if (!page_table.GetPhysicalAddress(std::addressof(pa), va)) {
            continue;
        }
        const u64 pa_val = GetInteger(pa);
        if (out_count > 0 && out_runs.back().phys_addr + out_runs.back().size == pa_val) {
            out_runs.back().size += PageSize;
        } else {
            out_runs.push_back(PhysRun{pa_val, PageSize});
            ++out_count;
        }
    }
}

bool CaptureSnapshot(Core::System& system, KProcess& process, Snapshot& out) {
    auto& page_table = process.GetPageTable();

    out = Snapshot{};
    out.layout = RegionLayout{
        .program_id = process.GetProgramId(),
        .address_space_start = GetInteger(page_table.GetAddressSpaceStart()),
        .address_space_size = page_table.GetAddressSpaceSize(),
        .heap_region_start = GetInteger(page_table.GetHeapRegionStart()),
        .heap_region_size = page_table.GetHeapRegionSize(),
        .current_heap_size = page_table.GetCurrentHeapSize(),
        .max_heap_size = page_table.GetMaxHeapSize(),
        .alias_region_start = GetInteger(page_table.GetAliasRegionStart()),
        .alias_region_size = page_table.GetAliasRegionSize(),
        .alias_region_extra_size = page_table.GetAliasRegionExtraSize(),
        .stack_region_start = GetInteger(page_table.GetStackRegionStart()),
        .stack_region_size = page_table.GetStackRegionSize(),
        .kernel_map_region_start = GetInteger(page_table.GetKernelMapRegionStart()),
        .kernel_map_region_size = page_table.GetKernelMapRegionSize(),
        .code_region_start = GetInteger(page_table.GetCodeRegionStart()),
        .code_region_size = page_table.GetCodeRegionSize(),
        .alias_code_region_start = GetInteger(page_table.GetAliasCodeRegionStart()),
        .alias_code_region_size = page_table.GetAliasCodeRegionSize(),
        .code_entry_point = GetInteger(process.GetEntryPoint()),
        .address_space_width = page_table.GetAddressSpaceWidth(),
        .allocate_option = page_table.GetAllocateOption(),
    };

    Loader::AppLoader::Modules modules;
    if (system.GetAppLoader().ReadNSOModules(modules) == Loader::ResultStatus::Success) {
        out.code_modules.reserve(modules.size());
        for (const auto& [base, name] : modules) {
            out.code_modules.push_back(CodeModule{static_cast<u64>(base), name});
        }
    }

    const u64 start = out.layout.address_space_start;
    const u64 end = start + out.layout.address_space_size;
    u64 addr = start;
    while (addr < end) {
        KMemoryInfo info{};
        Svc::PageInfo page_info{};
        if (page_table.QueryInfo(std::addressof(info), std::addressof(page_info), addr).IsError() ||
            info.GetSize() == 0) {
            return false;
        }
        const u64 next = info.GetEndAddress();
        if (next <= addr) {
            return false;
        }

        SavedBlock blk{
            .address = info.GetAddress(),
            .size = info.GetSize(),
            .state = static_cast<u32>(info.GetState()),
            .ipc_lock_count = info.GetIpcLockCount(),
            .ipc_disable_merge_count = info.GetIpcDisableMergeCount(),
            .device_use_count = info.m_device_use_count,
            .device_disable_merge_left_count = info.m_device_disable_merge_left_count,
            .device_disable_merge_right_count = info.m_device_disable_merge_right_count,
            .permission = static_cast<u8>(info.GetPermission()),
            .original_permission = static_cast<u8>(info.GetOriginalPermission()),
            .attribute = static_cast<u8>(info.GetAttribute()),
            .disable_merge_attribute = static_cast<u8>(info.GetDisableMergeAttribute()),
        };
        AppendPhysicalRuns(page_table, info, out.phys_runs, blk.phys_run_start, blk.phys_run_count);
        out.blocks.push_back(blk);
        addr = next;
    }
    return true;
}

bool SerializeSnapshot(Archive& ar, Snapshot& snapshot) {
    ar.Do(snapshot.layout);

    u64 module_count = snapshot.code_modules.size();
    ar.Do(module_count);
    if (ar.IsReading()) {
        if (!ar.Ok() || module_count > ar.Remaining() / sizeof(u64)) {
            ar.Fail("code module count exceeds remaining data");
            return false;
        }
        snapshot.code_modules.resize(static_cast<size_t>(module_count));
    }
    for (auto& mod : snapshot.code_modules) {
        ar.Do(mod.base);
        ar.Do(mod.name);
        if (!ar.Ok()) {
            return false;
        }
    }

    ar.Do(snapshot.blocks);
    ar.Do(snapshot.phys_runs);
    return ar.Ok();
}

std::vector<LockedRun> BuildLockedRunIndex(const Snapshot& s) {
    std::vector<LockedRun> index;
    for (size_t i = 0; i < s.blocks.size(); ++i) {
        const auto& blk = s.blocks[i];
        const auto state = blk.MemoryState();
        const auto attr = blk.Attribute();
        if (False(attr & KMemoryAttribute::Locked) || True(attr & ImmutableLockAttributes)) {
            continue;
        }
        if (False(state & (KMemoryState::FlagCanAlias | KMemoryState::FlagCanTransfer))) {
            continue;
        }
        u64 va_offset = 0;
        for (u32 r = 0; r < blk.phys_run_count; ++r) {
            const auto& run = s.phys_runs[blk.phys_run_start + r];
            index.push_back(LockedRun{
                .phys_start = run.phys_addr,
                .phys_end = run.phys_addr + run.size,
                .va_start = blk.address + va_offset,
                .block_index = i,
            });
            va_offset += run.size;
        }
    }
    std::sort(index.begin(), index.end(), [](const LockedRun& a, const LockedRun& b) {
        return a.phys_start < b.phys_start;
    });
    return index;
}

bool VerifyPhysicalMatch(const Snapshot& s, size_t src_idx, u64 src_va, const SavedBlock& dst) {
    if (dst.phys_run_count == 0) {
        return false;
    }
    const auto& src = s.blocks[src_idx];
    if (src_va < src.address || src_va + dst.size > src.EndAddress()) {
        return false;
    }
    u64 src_skip = src_va - src.address;
    u32 src_run_idx = 0;
    while (src_run_idx < src.phys_run_count &&
           src_skip >= s.phys_runs[src.phys_run_start + src_run_idx].size) {
        src_skip -= s.phys_runs[src.phys_run_start + src_run_idx].size;
        ++src_run_idx;
    }
    if (src_run_idx >= src.phys_run_count) {
        return false;
    }

    u64 src_pa = s.phys_runs[src.phys_run_start + src_run_idx].phys_addr + src_skip;
    u64 src_rem = s.phys_runs[src.phys_run_start + src_run_idx].size - src_skip;

    for (u32 d = 0; d < dst.phys_run_count; ++d) {
        u64 dst_pa = s.phys_runs[dst.phys_run_start + d].phys_addr;
        u64 dst_rem = s.phys_runs[dst.phys_run_start + d].size;
        while (dst_rem > 0) {
            if (src_rem == 0) {
                ++src_run_idx;
                if (src_run_idx >= src.phys_run_count) {
                    return false;
                }
                src_pa = s.phys_runs[src.phys_run_start + src_run_idx].phys_addr;
                src_rem = s.phys_runs[src.phys_run_start + src_run_idx].size;
            }
            if (dst_pa != src_pa) {
                return false;
            }
            const u64 step = (std::min)(dst_rem, src_rem);
            dst_pa += step;
            src_pa += step;
            dst_rem -= step;
            src_rem -= step;
        }
    }
    return true;
}

AliasMatch MatchAliasSource(const Snapshot& s, const std::vector<LockedRun>& index,
                           const SavedBlock& dst) {
    if (dst.phys_run_count == 0) {
        return {};
    }
    const u64 target_pa = s.phys_runs[dst.phys_run_start].phys_addr;
    auto it = std::upper_bound(
        index.begin(), index.end(), target_pa,
        [](u64 pa, const LockedRun& run) { return pa < run.phys_start; });
    if (it == index.begin()) {
        return {};
    }
    --it;
    if (target_pa < it->phys_start || target_pa >= it->phys_end) {
        return {};
    }
    const u64 src_va = it->va_start + (target_pa - it->phys_start);
    const auto& src = s.blocks[it->block_index];

    const auto dst_svc = dst.SvcState();
    const auto src_state = src.MemoryState();
    if (dst_svc == Svc::MemoryState::Stack) {
        if (False(src_state & KMemoryState::FlagCanAlias) ||
            src.Permission() != (KMemoryPermission::KernelRead | KMemoryPermission::NotMapped)) {
            return {};
        }
    } else if (dst_svc == Svc::MemoryState::AliasCode ||
               dst_svc == Svc::MemoryState::AliasCodeData) {
        if (src_state != KMemoryState::Normal ||
            src.Permission() != (KMemoryPermission::KernelRead | KMemoryPermission::NotMapped)) {
            return {};
        }
    } else if (dst_svc == Svc::MemoryState::Transferred ||
               dst_svc == Svc::MemoryState::SharedTransferred) {
        if (False(src_state & KMemoryState::FlagCanTransfer)) {
            return {};
        }
        const auto owner_perm = ToSvcPermission(src.Permission());
        if (!owner_perm) {
            return {};
        }
        const bool expected_shared = (*owner_perm != Svc::MemoryPermission::None);
        const bool is_shared = (dst_svc == Svc::MemoryState::SharedTransferred);
        if (expected_shared != is_shared ||
            (*owner_perm != Svc::MemoryPermission::None && *owner_perm != Svc::MemoryPermission::Read &&
             *owner_perm != Svc::MemoryPermission::ReadWrite)) {
            return {};
        }
    } else {
        return {};
    }

    if (!VerifyPhysicalMatch(s, it->block_index, src_va, dst)) {
        return {};
    }
    return AliasMatch{.matched = true, .src_address = src_va, .src_block_index = it->block_index};
}

void ResolveAliases(const Snapshot& s, std::vector<AliasMatch>& out_aliases,
                    std::vector<bool>& out_claimed) {
    out_aliases.assign(s.blocks.size(), AliasMatch{});
    out_claimed.assign(s.blocks.size(), false);
    const std::vector<LockedRun> index = BuildLockedRunIndex(s);

    for (size_t i = 0; i < s.blocks.size(); ++i) {
        const auto svc_state = s.blocks[i].SvcState();
        if (svc_state != Svc::MemoryState::Stack && svc_state != Svc::MemoryState::AliasCode &&
            svc_state != Svc::MemoryState::AliasCodeData &&
            svc_state != Svc::MemoryState::Transferred &&
            svc_state != Svc::MemoryState::SharedTransferred) {
            continue;
        }
        if (True(s.blocks[i].Attribute() & ImmutableLockAttributes)) {
            continue;
        }
        const AliasMatch match = MatchAliasSource(s, index, s.blocks[i]);
        if (match.matched) {
            out_aliases[i] = match;
            out_claimed[match.src_block_index] = true;
        }
    }
}

std::vector<AddressInterval> CollectStateIntervals(const Snapshot& s, KMemoryState target_state) {
    std::vector<AddressInterval> intervals;
    for (const auto& blk : s.blocks) {
        if (blk.MemoryState() != target_state) {
            continue;
        }
        if (!intervals.empty() && intervals.back().end == blk.address) {
            intervals.back().end = blk.EndAddress();
        } else {
            intervals.push_back(AddressInterval{blk.address, blk.EndAddress()});
        }
    }
    return intervals;
}

bool ValidateBlockListIntegrity(const Snapshot& s) {
    if (s.blocks.empty()) {
        return false;
    }
    u64 expected = s.layout.address_space_start;
    const u64 as_end = s.layout.address_space_start + s.layout.address_space_size;
    for (const auto& blk : s.blocks) {
        if (blk.address != expected || blk.size == 0 || !Common::IsAligned(blk.address, PageSize) ||
            !Common::IsAligned(blk.size, PageSize) || blk.address + blk.size < blk.address) {
            return false;
        }
        if (static_cast<u64>(blk.phys_run_start) + blk.phys_run_count > s.phys_runs.size()) {
            return false;
        }
        if (IsBlockMapped(blk.MemoryState())) {
            u64 run_bytes = 0;
            for (u32 r = 0; r < blk.phys_run_count; ++r) {
                const auto& run = s.phys_runs[blk.phys_run_start + r];
                if (run.size == 0 || !Common::IsAligned(run.phys_addr, PageSize) ||
                    !Common::IsAligned(run.size, PageSize) || run.size > blk.size - run_bytes ||
                    run.phys_addr + run.size < run.phys_addr) {
                    return false;
                }
                run_bytes += run.size;
            }
            if (blk.phys_run_count > 0 && run_bytes != blk.size) {
                return false;
            }
        }
        expected = blk.EndAddress();
    }
    return expected == as_end;
}

Result ValidateSnapshot(KProcess& process, const Snapshot& saved, const Snapshot& current,
                        bool allow_svci_shared, ResolutionPlan& plan,
                        std::vector<UnsupportedBlock>& unsupported,
                        std::vector<PendingSharedBlock>& pending_shared) {
    if (saved.layout.program_id != current.layout.program_id) {
        return Result::ProgramMismatch;
    }

    const auto& sl = saved.layout;
    const auto& cl = current.layout;
    bool layout_differs = false;
    const auto check_region = [&layout_differs](const char* name, u64 saved_value, u64 current_value) {
        if (saved_value != current_value) {
            LOG_ERROR(Core, "Save state: process {} differs: save state {:#x}, this boot {:#x}", name,
                      saved_value, current_value);
            layout_differs = true;
        }
    };
    check_region("address_space_width", sl.address_space_width, cl.address_space_width);
    check_region("address_space_start", sl.address_space_start, cl.address_space_start);
    check_region("address_space_size", sl.address_space_size, cl.address_space_size);
    check_region("heap_region_start", sl.heap_region_start, cl.heap_region_start);
    check_region("heap_region_size", sl.heap_region_size, cl.heap_region_size);
    check_region("alias_region_start", sl.alias_region_start, cl.alias_region_start);
    check_region("alias_region_size", sl.alias_region_size, cl.alias_region_size);
    check_region("alias_region_extra_size", sl.alias_region_extra_size, cl.alias_region_extra_size);
    check_region("stack_region_start", sl.stack_region_start, cl.stack_region_start);
    check_region("stack_region_size", sl.stack_region_size, cl.stack_region_size);
    check_region("kernel_map_region_start", sl.kernel_map_region_start, cl.kernel_map_region_start);
    check_region("kernel_map_region_size", sl.kernel_map_region_size, cl.kernel_map_region_size);
    check_region("code_region_start", sl.code_region_start, cl.code_region_start);
    check_region("code_region_size", sl.code_region_size, cl.code_region_size);
    check_region("alias_code_region_start", sl.alias_code_region_start, cl.alias_code_region_start);
    check_region("alias_code_region_size", sl.alias_code_region_size, cl.alias_code_region_size);
    if (layout_differs) {
        LOG_ERROR(Core, "Save state: process address-space region bounds differ from save state");
        return Result::LayoutMismatch;
    }

    if (sl.code_entry_point != cl.code_entry_point || saved.code_modules != current.code_modules) {
        LOG_ERROR(Core, "Save state: code module layout differs from save state (entry {:#x} vs {:#x})",
                  sl.code_entry_point, cl.code_entry_point);
        return Result::LayoutMismatch;
    }

    if (!Common::IsAligned(sl.current_heap_size, PageSize) ||
        sl.current_heap_size > sl.heap_region_size) {
        return Result::Corrupt;
    }
    if (cl.max_heap_size != 0 && sl.current_heap_size > cl.max_heap_size) {
        LOG_ERROR(Core, "Save state: saved heap size {:#x} exceeds current max heap size {:#x}",
                  sl.current_heap_size, cl.max_heap_size);
        return Result::LayoutMismatch;
    }

    if (!ValidateBlockListIntegrity(saved)) {
        return Result::Corrupt;
    }

    {
        const u64 heap_begin = sl.heap_region_start;
        const u64 heap_end = heap_begin + sl.current_heap_size;
        u64 covered = 0;
        for (const auto& blk : saved.blocks) {
            if (blk.MemoryState() != KMemoryState::Normal) {
                continue;
            }
            const u64 lo = (std::max)(blk.address, heap_begin);
            const u64 hi = (std::min)(blk.EndAddress(), heap_end);
            if (lo < hi) {
                covered += hi - lo;
            }
        }
        if (covered != sl.current_heap_size) {
            LOG_ERROR(Core,
                      "Save state: saved heap blocks cover {:#x} of the {:#x}-byte heap",
                      covered, sl.current_heap_size);
            return Result::Corrupt;
        }
    }

    if (CollectStateIntervals(saved, KMemoryState::CodeData) !=
        CollectStateIntervals(current, KMemoryState::CodeData)) {
        LOG_ERROR(Core, "Save state: CodeData address intervals differ from current process");
        return Result::LayoutMismatch;
    }

    ResolveAliases(saved, plan.saved_aliases, plan.saved_src_claimed);
    ResolveAliases(current, plan.current_aliases, plan.current_src_claimed);

    const size_t main_stack_size = process.GetMainStackSize();
    std::optional<size_t> unaliased_saved_stack;
    std::optional<size_t> unaliased_current_stack;
    size_t unaliased_saved_stack_count = 0;
    size_t unaliased_current_stack_count = 0;
    for (size_t i = 0; i < saved.blocks.size(); ++i) {
        if (saved.blocks[i].MemoryState() == KMemoryState::Stack && !plan.saved_aliases[i].matched) {
            unaliased_saved_stack = i;
            ++unaliased_saved_stack_count;
        }
    }
    for (size_t i = 0; i < current.blocks.size(); ++i) {
        if (current.blocks[i].MemoryState() == KMemoryState::Stack &&
            !plan.current_aliases[i].matched) {
            unaliased_current_stack = i;
            ++unaliased_current_stack_count;
        }
    }
    if (main_stack_size != 0 && unaliased_saved_stack_count == 1 &&
        unaliased_current_stack_count == 1 &&
        saved.blocks[*unaliased_saved_stack].size == main_stack_size &&
        current.blocks[*unaliased_current_stack].size == main_stack_size) {
        plan.main_stack_saved_idx = unaliased_saved_stack;
        plan.main_stack_current_idx = unaliased_current_stack;
    }

    auto& page_table = process.GetPageTable();

    for (size_t i = 0; i < saved.blocks.size(); ++i) {
        const auto& blk = saved.blocks[i];
        const auto state = blk.MemoryState();
        const auto svc_state = blk.SvcState();
        const auto attr = blk.Attribute();

        if (True(attr & ImmutableLockAttributes) || blk.ipc_lock_count > 0 ||
            blk.device_use_count > 0) {
            const auto cur_idx = FindIdenticalBlockIndex(current, blk);
            if (!cur_idx) {
                RecordUnsupported(unsupported, blk,
                                  "IPC-locked or device-shared block cannot be recreated");
            } else if ((svc_state == Svc::MemoryState::Transferred ||
                        svc_state == Svc::MemoryState::SharedTransferred) &&
                       !TransferSourcesMatch(saved, plan, i, current, *cur_idx)) {
                RecordUnsupported(unsupported, blk,
                                  "device-shared TransferMemory mapping has a different backing "
                                  "than current process");
            }
            continue;
        }

        switch (svc_state) {
        case Svc::MemoryState::Free:
            break;
        case Svc::MemoryState::Inaccessible:
        case Svc::MemoryState::Kernel:
        case Svc::MemoryState::Code:
            if (!HasIdenticalBlock(current, blk)) {
                RecordUnsupported(unsupported, blk,
                                  "immutable kernel/code block does not match current process");
            }
            break;
        case Svc::MemoryState::CodeData: {
            if (OverlappingCurrentHasPermissionLockMismatch(current, blk)) {
                RecordUnsupported(unsupported, blk,
                                  "current process has PermissionLocked on CodeData");
                break;
            }
            if (True(attr & KMemoryAttribute::Locked)) {
                const auto perm = blk.Permission();
                const bool valid_code_mem_lock =
                    perm == (KMemoryPermission::KernelReadWrite | KMemoryPermission::NotMapped);
                if (!valid_code_mem_lock && !ToSvcPermission(perm)) {
                    RecordUnsupported(unsupported, blk, "unsupported Locked permission on CodeData");
                }
            } else {
                const auto perm = ToSvcPermission(blk.Permission());
                if (!perm || *perm == Svc::MemoryPermission::ReadExecute) {
                    RecordUnsupported(unsupported, blk, "unsupported CodeData permission");
                }
            }
            break;
        }
        case Svc::MemoryState::Normal: {
            const bool in_heap = blk.address >= sl.heap_region_start &&
                                 blk.EndAddress() <= sl.heap_region_start + sl.current_heap_size;
            const bool in_alias = page_table.IsInAliasRegion(blk.address, blk.size);
            if (!in_heap && !in_alias) {
                RecordUnsupported(unsupported, blk,
                                  "Normal block lies outside heap and alias regions");
                break;
            }
            if (True(attr & KMemoryAttribute::PermissionLocked) ||
                OverlappingCurrentHasPermissionLockMismatch(current, blk)) {
                RecordUnsupported(unsupported, blk,
                                  "Normal block cannot carry or clear PermissionLocked");
                break;
            }
            if (True(attr & KMemoryAttribute::Locked)) {
                const auto perm = blk.Permission();
                const bool valid_code_mem_lock =
                    perm == (KMemoryPermission::KernelReadWrite | KMemoryPermission::NotMapped);
                if (!valid_code_mem_lock && !ToSvcPermission(perm)) {
                    RecordUnsupported(unsupported, blk, "unsupported Locked permission on Normal");
                }
            } else {
                const auto perm = ToSvcPermission(blk.Permission());
                if (!perm || *perm == Svc::MemoryPermission::ReadExecute) {
                    RecordUnsupported(unsupported, blk, "unsupported Normal permission");
                }
            }
            break;
        }
        case Svc::MemoryState::Stack:
            if (plan.saved_aliases[i].matched) {
                if (blk.Permission() != KMemoryPermission::UserReadWrite ||
                    attr != KMemoryAttribute::None ||
                    !page_table.Contains(blk.address, blk.size)) {
                    RecordUnsupported(unsupported, blk,
                                      "aliased Stack block has unsupported permission/attribute");
                }
            } else if (HasIdenticalBlock(current, blk)) {
                break;
            } else if (plan.main_stack_saved_idx == i &&
                       page_table.CanContain(blk.address, blk.size, KMemoryState::Stack) &&
                       blk.Permission() == KMemoryPermission::UserReadWrite &&
                       attr == KMemoryAttribute::None) {
                break;
            } else {
                RecordUnsupported(unsupported, blk,
                                  "Stack block has no matching alias source in process");
            }
            break;
        case Svc::MemoryState::AliasCode:
        case Svc::MemoryState::AliasCodeData:
            if (plan.saved_aliases[i].matched) {
                if (True(attr & KMemoryAttribute::Locked)) {
                    RecordUnsupported(unsupported, blk,
                                      "matched AliasCode/AliasCodeData block cannot be Locked");
                    break;
                }
                if (!page_table.CanContain(blk.address, blk.size, KMemoryState::AliasCode) ||
                    OverlappingCurrentHasPermissionLockMismatch(current, blk)) {
                    RecordUnsupported(unsupported, blk,
                                      "AliasCode block out of region or PermissionLocked conflict");
                    break;
                }
                const auto perm = ToSvcPermission(blk.Permission());
                if (!perm) {
                    RecordUnsupported(unsupported, blk, "unsupported AliasCode permission");
                    break;
                }
                if (state == KMemoryState::AliasCode &&
                    (*perm == Svc::MemoryPermission::ReadWrite || attr != KMemoryAttribute::None)) {
                    RecordUnsupported(unsupported, blk, "invalid AliasCode state/attributes");
                } else if (state == KMemoryState::AliasCodeData &&
                           *perm == Svc::MemoryPermission::ReadExecute) {
                    RecordUnsupported(unsupported, blk, "AliasCodeData cannot be ReadExecute");
                }
            } else if (!HasIdenticalBlock(current, blk)) {
                RecordUnsupported(unsupported, blk,
                                  "AliasCode/AliasCodeData has no matching Normal source");
            }
            break;
        case Svc::MemoryState::Transferred:
        case Svc::MemoryState::SharedTransferred:
            if (const auto cur_idx = FindIdenticalBlockIndex(current, blk)) {
                if (TransferSourcesMatch(saved, plan, i, current, *cur_idx)) {
                    break;
                }
                RecordUnsupported(unsupported, blk,
                                  "TransferMemory mapping matches destination but has a different "
                                  "source than current process");
                break;
            }
            if (plan.saved_aliases[i].matched &&
                page_table.CanContain(blk.address, blk.size, state) &&
                blk.Permission() == KMemoryPermission::UserReadWrite &&
                False(attr & ~KMemoryAttribute::SetMask)) {
                break;
            }
            RecordUnsupported(unsupported, blk,
                              "TransferMemory mapping owned by external process or service");
            break;
        case Svc::MemoryState::Shared:
            if (!HasIdenticalBlock(current, blk)) {
                if (!allow_svci_shared) {
                    RecordUnsupported(
                        unsupported, blk,
                        "Shared memory owned by HLE service (cannot recreate on same-boot rewind)");
                    break;
                }
                const auto perm = ToSvcPermission(blk.Permission());
                if (attr != KMemoryAttribute::None ||
                    !page_table.CanContain(blk.address, blk.size, KMemoryState::Shared) ||
                    !perm ||
                    (*perm != Svc::MemoryPermission::Read &&
                     *perm != Svc::MemoryPermission::ReadWrite)) {
                    RecordUnsupported(
                        unsupported, blk,
                        "Shared memory block has invalid region, permission, or attributes");
                    break;
                }
                pending_shared.push_back(PendingSharedBlock{
                    .address = blk.address,
                    .size = blk.size,
                    .permission = *perm,
                });
            }
            break;
        case Svc::MemoryState::Io:
            if (!HasIdenticalBlock(current, blk)) {
                RecordUnsupported(unsupported, blk,
                                  "device/IO mapping (e.g. VI shared buffer) cannot be recreated");
            }
            break;
        case Svc::MemoryState::ThreadLocal: {
            if (blk.Permission() != KMemoryPermission::UserReadWrite ||
                attr != KMemoryAttribute::None ||
                !page_table.CanContain(blk.address, blk.size, KMemoryState::ThreadLocal)) {
                RecordUnsupported(
                    unsupported, blk,
                    "ThreadLocal block has invalid region, permission, or attribute");
                break;
            }
            auto it = std::upper_bound(
                current.blocks.begin(), current.blocks.end(), blk.address,
                [](u64 addr, const SavedBlock& cur) { return addr < cur.EndAddress(); });
            for (; it != current.blocks.end() && it->address < blk.EndAddress(); ++it) {
                const auto cur_svc = it->SvcState();
                if (cur_svc != Svc::MemoryState::Free && cur_svc != Svc::MemoryState::ThreadLocal) {
                    RecordUnsupported(
                        unsupported, blk,
                        "ThreadLocal block overlaps non-ThreadLocal mapping in current process");
                    break;
                }
            }
            break;
        }
        case Svc::MemoryState::Static:
        case Svc::MemoryState::Ipc:
        case Svc::MemoryState::NonSecureIpc:
        case Svc::MemoryState::NonDeviceIpc:
        case Svc::MemoryState::SharedCode:
        case Svc::MemoryState::GeneratedCode:
        case Svc::MemoryState::CodeOut:
        case Svc::MemoryState::Coverage:
        case Svc::MemoryState::Insecure:
        default:
            if (!HasIdenticalBlock(current, blk)) {
                RecordUnsupported(unsupported, blk,
                                  fmt::format("{} mapping cannot be recreated from KProcessPageTable",
                                              MemoryStateName(state)));
            }
            break;
        }
    }

    for (size_t i = 0; i < current.blocks.size(); ++i) {
        const auto& blk = current.blocks[i];
        if (HasIdenticalBlock(saved, blk)) {
            continue;
        }
        const auto svc_state = blk.SvcState();
        const auto attr = blk.Attribute();

        if (True(attr & ImmutableLockAttributes) || blk.ipc_lock_count > 0 ||
            blk.device_use_count > 0) {
            RecordUnsupported(unsupported, blk,
                              "current block is IPC-locked or device-shared and differs from state");
            continue;
        }

        switch (svc_state) {
        case Svc::MemoryState::Free:
            break;
        case Svc::MemoryState::CodeData:
            if (True(attr & KMemoryAttribute::Locked)) {
                RecordUnsupported(
                    unsupported, blk,
                    "current CodeData block holds a CodeMemory lock not in save state");
            }
            break;
        case Svc::MemoryState::Normal:
            if (True(attr & KMemoryAttribute::Locked) && !plan.current_src_claimed[i]) {
                RecordUnsupported(
                    unsupported, blk,
                    "current Normal block holds a TransferMemory/CodeMemory lock not in save state");
            }
            break;
        case Svc::MemoryState::Stack:
            if (!plan.current_aliases[i].matched && plan.main_stack_current_idx != i) {
                RecordUnsupported(unsupported, blk,
                                  "current unaliased Stack block differs from save state");
            }
            break;
        case Svc::MemoryState::AliasCode:
        case Svc::MemoryState::AliasCodeData:
            if (!plan.current_aliases[i].matched) {
                RecordUnsupported(unsupported, blk,
                                  "current AliasCode block has no matching Normal source to unmap");
            } else if (True(attr & KMemoryAttribute::Locked)) {
                RecordUnsupported(unsupported, blk,
                                  "current AliasCode/AliasCodeData block is Locked");
            }
            break;
        case Svc::MemoryState::Transferred:
        case Svc::MemoryState::SharedTransferred:
            RecordUnsupported(unsupported, blk,
                              "current process has a live TransferMemory mapping not in save state");
            break;
        case Svc::MemoryState::ThreadLocal:
            if (blk.Permission() != KMemoryPermission::UserReadWrite ||
                attr != KMemoryAttribute::None) {
                RecordUnsupported(
                    unsupported, blk,
                    "current ThreadLocal block has unexpected permission or attributes");
            }
            break;
        default:
            RecordUnsupported(
                unsupported, blk,
                fmt::format("current {} block differs from save state and cannot be modified",
                            MemoryStateName(blk.MemoryState())));
            break;
        }
    }

    if (!unsupported.empty()) {
        for (const auto& u : unsupported) {
            LOG_ERROR(Core,
                      "Save state: unsupported block {:#x}+{:#x} state={} perm={:#x} attr={:#x} "
                      "ipc={} dev={}: {}",
                      u.address, u.size, MemoryStateName(u.state), static_cast<u32>(u.permission),
                      static_cast<u32>(u.attribute), u.ipc_lock_count, u.device_use_count,
                      u.reason);
        }
        return Result::LayoutMismatch;
    }

    return Result::Success;
}

bool ReconcileAliasRegion(Kernel::KernelCore& kernel, KProcess& process,
                          KProcessPageTable& page_table, const Snapshot& saved,
                          const Snapshot& current, bool map_pass) {
    const u64 alias_start = saved.layout.alias_region_start;
    const u64 alias_end = alias_start + saved.layout.alias_region_size;
    if (alias_start >= alias_end) {
        return true;
    }

    auto find_at = [](const Snapshot& s, u64 addr) {
        auto it = std::upper_bound(
            s.blocks.begin(), s.blocks.end(), addr,
            [](u64 a, const SavedBlock& blk) { return a < blk.EndAddress(); });
        return it;
    };

    u64 pos = alias_start;
    if (!map_pass) {
        u64 unmap_start = 0;
        u64 unmap_size = 0;
        auto flush_unmap = [&]() {
            if (unmap_size == 0) {
                return true;
            }
            const auto res = page_table.UnmapPhysicalMemory(unmap_start, unmap_size);
            unmap_size = 0;
            return res.IsSuccess();
        };
        while (pos < alias_end) {
            const auto cur_it = find_at(current, pos);
            const auto sav_it = find_at(saved, pos);
            const u64 next = (std::min)({alias_end, cur_it->EndAddress(), sav_it->EndAddress()});
            const auto sav_state = sav_it->MemoryState();
            if (cur_it->MemoryState() == KMemoryState::Normal &&
                (sav_state == KMemoryState::Free || sav_state == KMemoryState::Stack)) {
                if (unmap_size == 0) {
                    unmap_start = pos;
                }
                unmap_size += (next - pos);
            } else if (!flush_unmap()) {
                return false;
            }
            pos = next;
        }
        return flush_unmap();
    }

    u64 map_start = 0;
    u64 map_size = 0;
    auto flush_map = [&]() {
        if (map_size == 0) {
            return true;
        }
        Kernel::KThread* const cur_thread = kernel.GetCurrentEmuThread();
        if (cur_thread == nullptr || cur_thread->GetOwnerProcess() != std::addressof(process)) {
            return false;
        }
        const auto res = page_table.MapPhysicalMemory(map_start, map_size);
        map_size = 0;
        return res.IsSuccess();
    };
    while (pos < alias_end) {
        const auto cur_it = find_at(current, pos);
        const auto sav_it = find_at(saved, pos);
        const u64 next = (std::min)({alias_end, cur_it->EndAddress(), sav_it->EndAddress()});
        if (cur_it->MemoryState() == KMemoryState::Free &&
            sav_it->MemoryState() == KMemoryState::Normal) {
            if (map_size == 0) {
                map_start = pos;
            }
            map_size += (next - pos);
        } else if (!flush_map()) {
            return false;
        }
        pos = next;
    }
    return flush_map();
}

Result ApplySnapshot(Kernel::KernelCore& kernel, KProcess& process, const Snapshot& saved,
                     const Snapshot& current, const ResolutionPlan& plan) {
    Kernel::KThread* const prev_emu_thread = kernel.GetCurrentEmuThread();
    if (!process.GetThreadList().empty() &&
        (prev_emu_thread == nullptr ||
         prev_emu_thread->GetOwnerProcess() != std::addressof(process))) {
        kernel.SetCurrentEmuThread(std::addressof(process.GetThreadList().front()));
    }
    SCOPE_EXIT {
        kernel.SetCurrentEmuThread(prev_emu_thread);
    };

    auto& page_table = process.GetPageTable();

    for (size_t i = 0; i < current.blocks.size(); ++i) {
        if (!plan.current_aliases[i].matched) {
            continue;
        }
        const auto& blk = current.blocks[i];
        const u64 src_addr = plan.current_aliases[i].src_address;
        const auto svc_state = blk.SvcState();
        if (svc_state == Svc::MemoryState::Stack) {
            if (page_table.UnmapMemory(blk.address, src_addr, blk.size).IsError()) {
                return Result::LayoutMismatch;
            }
        } else if (svc_state == Svc::MemoryState::AliasCode ||
                   svc_state == Svc::MemoryState::AliasCodeData) {
            if (True(blk.Attribute() & MutableAttributes)) {
                if (page_table
                        .SetMemoryAttribute(blk.address, blk.size, MutableAttributes,
                                            KMemoryAttribute::None)
                        .IsError()) {
                    return Result::LayoutMismatch;
                }
            }
            if (page_table.UnmapCodeMemory(blk.address, src_addr, blk.size).IsError()) {
                return Result::LayoutMismatch;
            }
        }
    }

    bool need_map_main_stack = false;
    if (plan.main_stack_current_idx && plan.main_stack_saved_idx) {
        const auto& cur_stk = current.blocks[*plan.main_stack_current_idx];
        const auto& sav_stk = saved.blocks[*plan.main_stack_saved_idx];
        if (cur_stk.address != sav_stk.address) {
            if (page_table
                    .UnmapPages(cur_stk.address, cur_stk.size / PageSize, KMemoryState::Stack)
                    .IsError()) {
                return Result::LayoutMismatch;
            }
            need_map_main_stack = true;
        }
    }

    {
        const u64 start = saved.layout.address_space_start;
        const u64 end = start + saved.layout.address_space_size;
        u64 addr = start;
        while (addr < end) {
            KMemoryInfo info{};
            Svc::PageInfo page_info{};
            if (page_table.QueryInfo(std::addressof(info), std::addressof(page_info), addr)
                    .IsError() ||
                info.GetSize() == 0) {
                return Result::LayoutMismatch;
            }
            const u64 next = info.GetEndAddress();
            const auto state = info.GetState();
            const auto attr = info.GetAttribute();
            const bool is_normal_or_code_data =
                (state == KMemoryState::Normal || state == KMemoryState::CodeData);
            const bool locked = True(attr & (KMemoryAttribute::Locked | ImmutableLockAttributes |
                                             KMemoryAttribute::PermissionLocked));
            if (is_normal_or_code_data && !locked) {
                if (True(attr & MutableAttributes)) {
                    if (page_table
                            .SetMemoryAttribute(info.GetAddress(), info.GetSize(),
                                                MutableAttributes, KMemoryAttribute::None)
                            .IsError()) {
                        return Result::LayoutMismatch;
                    }
                }
                if (info.GetPermission() != KMemoryPermission::UserReadWrite) {
                    if (page_table
                            .SetMemoryPermission(info.GetAddress(), info.GetSize(),
                                                 Svc::MemoryPermission::ReadWrite)
                            .IsError()) {
                        return Result::LayoutMismatch;
                    }
                }
            }
            addr = next;
        }
    }

    if (!ReconcileAliasRegion(kernel, process, page_table, saved, current, false)) {
        return Result::LayoutMismatch;
    }

    if (page_table.GetCurrentHeapSize() != saved.layout.current_heap_size) {
        KProcessAddress unused{};
        if (page_table.SetHeapSize(std::addressof(unused), saved.layout.current_heap_size)
                .IsError()) {
            return Result::LayoutMismatch;
        }
    }

    if (!ReconcileAliasRegion(kernel, process, page_table, saved, current, true)) {
        return Result::LayoutMismatch;
    }

    if (need_map_main_stack) {
        const auto& sav_stk = saved.blocks[*plan.main_stack_saved_idx];
        if (page_table
                .MapPages(sav_stk.address, sav_stk.size / PageSize, KMemoryState::Stack,
                          KMemoryPermission::UserReadWrite)
                .IsError()) {
            return Result::LayoutMismatch;
        }
    }

    for (size_t i = 0; i < saved.blocks.size(); ++i) {
        if (saved.blocks[i].SvcState() != Svc::MemoryState::Stack) {
            continue;
        }
        if (!plan.saved_aliases[i].matched) {
            continue;
        }
        const auto& blk = saved.blocks[i];
        if (page_table.MapMemory(blk.address, plan.saved_aliases[i].src_address, blk.size)
                .IsError()) {
            return Result::LayoutMismatch;
        }
    }

    for (size_t i = 0; i < saved.blocks.size();) {
        const auto svc_state = saved.blocks[i].SvcState();
        if ((svc_state != Svc::MemoryState::AliasCode &&
             svc_state != Svc::MemoryState::AliasCodeData) ||
            !plan.saved_aliases[i].matched) {
            ++i;
            continue;
        }

        const size_t group_start = i;
        const size_t src_blk_idx = plan.saved_aliases[i].src_block_index;
        u64 group_size = saved.blocks[i].size;
        ++i;
        while (i < saved.blocks.size()) {
            const auto next_svc = saved.blocks[i].SvcState();
            if ((next_svc != Svc::MemoryState::AliasCode &&
                 next_svc != Svc::MemoryState::AliasCodeData) ||
                !plan.saved_aliases[i].matched ||
                plan.saved_aliases[i].src_block_index != src_blk_idx ||
                saved.blocks[i].address != saved.blocks[group_start].address + group_size ||
                plan.saved_aliases[i].src_address !=
                    plan.saved_aliases[group_start].src_address + group_size) {
                break;
            }
            group_size += saved.blocks[i].size;
            ++i;
        }

        if (page_table
                .MapCodeMemory(saved.blocks[group_start].address,
                               plan.saved_aliases[group_start].src_address, group_size)
                .IsError()) {
            return Result::LayoutMismatch;
        }

        for (size_t j = group_start; j < i; ++j) {
            const auto& blk = saved.blocks[j];
            if (blk.MemoryState() == KMemoryState::AliasCodeData) {
                if (page_table
                        .SetProcessMemoryPermission(blk.address, blk.size,
                                                    Svc::MemoryPermission::ReadWrite)
                        .IsError()) {
                    return Result::LayoutMismatch;
                }
            } else {
                const auto perm = ToSvcPermission(blk.Permission());
                if (!perm) {
                    return Result::LayoutMismatch;
                }
                if (page_table.SetProcessMemoryPermission(blk.address, blk.size, *perm).IsError()) {
                    return Result::LayoutMismatch;
                }
            }
        }
    }

    for (size_t i = 0; i < saved.blocks.size(); ++i) {
        const auto svc_state = saved.blocks[i].SvcState();
        if ((svc_state != Svc::MemoryState::Transferred &&
             svc_state != Svc::MemoryState::SharedTransferred) ||
            !plan.saved_aliases[i].matched) {
            continue;
        }
        const auto& dst = saved.blocks[i];
        if (const auto cur_idx = FindIdenticalBlockIndex(current, dst);
            cur_idx && TransferSourcesMatch(saved, plan, i, current, *cur_idx)) {
            continue;
        }
        const auto& src = saved.blocks[plan.saved_aliases[i].src_block_index];
        KPageGroup pg{kernel, page_table.GetBlockInfoManager()};
        if (page_table
                .LockForTransferMemory(std::addressof(pg), plan.saved_aliases[i].src_address,
                                       dst.size, src.Permission())
                .IsError()) {
            return Result::LayoutMismatch;
        }
        const ::Result map_res = page_table.MapPageGroup(dst.address, pg, dst.MemoryState(),
                                                       KMemoryPermission::UserReadWrite);
        pg.CloseAndReset(kernel);
        if (map_res.IsError()) {
            return Result::LayoutMismatch;
        }
    }

    for (size_t i = 0; i < saved.blocks.size(); ++i) {
        const auto& blk = saved.blocks[i];
        const auto state = blk.MemoryState();
        const auto attr = blk.Attribute();
        if ((state != KMemoryState::Normal && state != KMemoryState::CodeData) ||
            False(attr & KMemoryAttribute::Locked) || True(attr & ImmutableLockAttributes) ||
            plan.saved_src_claimed[i]) {
            continue;
        }
        KMemoryInfo cur_info{};
        Svc::PageInfo page_info{};
        if (page_table.QueryInfo(std::addressof(cur_info), std::addressof(page_info), blk.address)
                .IsError()) {
            return Result::LayoutMismatch;
        }
        if (True(cur_info.GetAttribute() & KMemoryAttribute::Locked)) {
            continue;
        }

        KPageGroup pg{kernel, page_table.GetBlockInfoManager()};
        ::Result lock_res = ResultSuccess;
        if (blk.Permission() ==
            (KMemoryPermission::KernelReadWrite | KMemoryPermission::NotMapped)) {
            lock_res = page_table.LockForCodeMemory(std::addressof(pg), blk.address, blk.size);
        } else {
            lock_res = page_table.LockForTransferMemory(std::addressof(pg), blk.address, blk.size,
                                                        blk.Permission());
        }
        pg.CloseAndReset(kernel);
        if (lock_res.IsError()) {
            return Result::LayoutMismatch;
        }
    }

    for (const auto& blk : saved.blocks) {
        const auto state = blk.MemoryState();
        const auto attr = blk.Attribute();
        if (True(attr & (KMemoryAttribute::Locked | ImmutableLockAttributes))) {
            continue;
        }
        if (False(state & (KMemoryState::FlagCanReprotect | KMemoryState::FlagCanChangeAttribute |
                           KMemoryState::FlagCanPermissionLock))) {
            continue;
        }

        KMemoryInfo cur_info{};
        Svc::PageInfo page_info{};
        if (page_table.QueryInfo(std::addressof(cur_info), std::addressof(page_info), blk.address)
                .IsError()) {
            return Result::LayoutMismatch;
        }

        if (True(state & KMemoryState::FlagCanReprotect) &&
            cur_info.GetPermission() != blk.Permission()) {
            const auto perm = ToSvcPermission(blk.Permission());
            if (!perm) {
                return Result::LayoutMismatch;
            }
            if (page_table.SetMemoryPermission(blk.address, blk.size, *perm).IsError()) {
                return Result::LayoutMismatch;
            }
        }

        const auto target_mutable = attr & MutableAttributes;
        if (True(state & KMemoryState::FlagCanChangeAttribute) &&
            (cur_info.GetAttribute() & MutableAttributes) != target_mutable) {
            if (page_table
                    .SetMemoryAttribute(blk.address, blk.size, MutableAttributes, target_mutable)
                    .IsError()) {
                return Result::LayoutMismatch;
            }
        }

        if (True(state & KMemoryState::FlagCanPermissionLock) &&
            True(attr & KMemoryAttribute::PermissionLocked) &&
            False(cur_info.GetAttribute() & KMemoryAttribute::PermissionLocked)) {
            if (page_table
                    .SetMemoryAttribute(blk.address, blk.size, KMemoryAttribute::PermissionLocked,
                                        KMemoryAttribute::PermissionLocked)
                    .IsError()) {
                return Result::LayoutMismatch;
            }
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

    Snapshot snapshot;
    if (!CaptureSnapshot(system, *process, snapshot)) {
        return Result::Corrupt;
    }
    if (!SerializeSnapshot(ar, snapshot)) {
        return Result::Corrupt;
    }

    LOG_INFO(Core, "Save state: {} page-table blocks ({} physical runs), heap {:#x}",
             snapshot.blocks.size(), snapshot.phys_runs.size(), snapshot.layout.current_heap_size);
    return Result::Success;
}

Result Load(Core::System& system, Archive& ar, u32 version, const LoadContext& ctx) {
    std::vector<UnsupportedBlock> unsupported;
    return Load(system, ar, version, ctx, std::addressof(unsupported));
}

Result Load(Core::System& system, Archive& ar, u32 version, const LoadContext& ctx,
            std::vector<UnsupportedBlock>* out_unsupported) {
    (void)version;
    auto* process = system.ApplicationProcess();
    if (process == nullptr) {
        return Result::NoApplication;
    }

    Snapshot saved;
    if (!SerializeSnapshot(ar, saved)) {
        if (ctx.phase == LoadPhase::Validate) {
            ClearPendingSharedBlocks();
        }
        return Result::Corrupt;
    }

    Snapshot current;
    if (!CaptureSnapshot(system, *process, current)) {
        if (ctx.phase == LoadPhase::Validate) {
            ClearPendingSharedBlocks();
        }
        return Result::Corrupt;
    }

    std::vector<UnsupportedBlock> local_unsupported;
    std::vector<UnsupportedBlock>& unsupported =
        out_unsupported != nullptr ? *out_unsupported : local_unsupported;
    unsupported.clear();

    ResolutionPlan plan;
    std::vector<PendingSharedBlock> pending_shared;
    const Result valid = ValidateSnapshot(*process, saved, current, ctx.fresh_boot, plan,
                                          unsupported, pending_shared);
    if (valid != Result::Success) {
        if (ctx.phase == LoadPhase::Validate) {
            ClearPendingSharedBlocks();
        }
        return valid;
    }

    if (ctx.phase == LoadPhase::Validate) {
        std::vector<ValidatedMemoryBlock> validated_memory;
        for (const auto& blk : saved.blocks) {
            if (ShouldSaveBlock(blk)) {
                validated_memory.push_back(ValidatedMemoryBlock{
                    .address = blk.address,
                    .size = blk.size,
                    .svc_state = static_cast<u32>(blk.SvcState()),
                    .permission = static_cast<u32>(blk.Permission()),
                });
            }
        }
        std::scoped_lock lk{g_shared_handoff_mutex};
        g_pending_shared_blocks = std::move(pending_shared);
        g_validated_memory_blocks = std::move(validated_memory);
        g_has_validated_memory_blocks = true;
        return Result::Success;
    }

    return ApplySnapshot(system.Kernel(), *process, saved, current, plan);
}

bool HasPendingSharedBlocks() {
    std::scoped_lock lk{g_shared_handoff_mutex};
    return !g_pending_shared_blocks.empty();
}

std::vector<PendingSharedBlock> GetPendingSharedBlocks() {
    std::scoped_lock lk{g_shared_handoff_mutex};
    return g_pending_shared_blocks;
}

bool HasValidatedMemoryBlocks() {
    std::scoped_lock lk{g_shared_handoff_mutex};
    return g_has_validated_memory_blocks;
}

std::vector<ValidatedMemoryBlock> GetValidatedMemoryBlocks() {
    std::scoped_lock lk{g_shared_handoff_mutex};
    return g_validated_memory_blocks;
}

void ClearPendingSharedBlocks() {
    std::scoped_lock lk{g_shared_handoff_mutex};
    g_pending_shared_blocks.clear();
    g_validated_memory_blocks.clear();
    g_has_validated_memory_blocks = false;
}

}
