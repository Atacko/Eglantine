// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string>
#include <vector>

#include "core/hle/kernel/k_memory_block.h"
#include "core/savestate/savestate.h"

namespace Core::SaveState::PageTableState {

inline constexpr u32 Tag = Common::SaveState::MakeTag("PMAP");
inline constexpr u32 Version = 1;

/// Describes a memory block in the saved or current process map that cannot be recreated
/// through KProcessPageTable operations alone (e.g. service-owned SharedMemory or device/IO
/// mappings) or whose immutable layout conflicts with the target process.
struct UnsupportedBlock {
    u64 address{};
    u64 size{};
    Kernel::KMemoryState state{};
    Kernel::KMemoryPermission permission{};
    Kernel::KMemoryAttribute attribute{};
    u16 ipc_lock_count{};
    u16 device_use_count{};
    std::string reason;
};

/// Describes a saved Shared memory block deferred to ServiceInventory (SVCI) on fresh-boot load.
struct PendingSharedBlock {
    u64 address{};
    u64 size{};
    Kernel::Svc::MemoryPermission permission{};
};

/// Saves the application process's KProcessPageTable memory map (all address-space blocks with
/// states, permissions, attributes, IPC/device counts, and physical backing runs for alias
/// resolution, plus heap size, region bounds, and code module bases).
Result Save(Core::System& system, Common::SaveState::Archive& ar);

/// Validates or applies the saved page-table layout onto the application process. Refuses with
/// Result::LayoutMismatch (or Result::ProgramMismatch / Result::Corrupt) and logs any unsupported
/// blocks when the layout cannot be produced from the current process.
Result Load(Core::System& system, Common::SaveState::Archive& ar, u32 version,
            const LoadContext& ctx);

/// Same as Load(), and additionally returns the list of unsupported/conflicting blocks when
/// validation fails with Result::LayoutMismatch.
Result Load(Core::System& system, Common::SaveState::Archive& ar, u32 version,
            const LoadContext& ctx, std::vector<UnsupportedBlock>* out_unsupported);

[[nodiscard]] bool HasPendingSharedBlocks();
[[nodiscard]] std::vector<PendingSharedBlock> GetPendingSharedBlocks();
void ClearPendingSharedBlocks();

} // namespace Core::SaveState::PageTableState
