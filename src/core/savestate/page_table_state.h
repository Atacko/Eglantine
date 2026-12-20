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

struct PendingSharedBlock {
    u64 address{};
    u64 size{};
    Kernel::Svc::MemoryPermission permission{};
};

struct ValidatedMemoryBlock {
    u64 address{};
    u64 size{};
    u32 svc_state{};
    u32 permission{};
};

Result Save(Core::System& system, Common::SaveState::Archive& ar);

Result Load(Core::System& system, Common::SaveState::Archive& ar, u32 version,
            const LoadContext& ctx);

Result Load(Core::System& system, Common::SaveState::Archive& ar, u32 version,
            const LoadContext& ctx, std::vector<UnsupportedBlock>* out_unsupported);

[[nodiscard]] bool HasPendingSharedBlocks();
[[nodiscard]] std::vector<PendingSharedBlock> GetPendingSharedBlocks();
[[nodiscard]] bool HasValidatedMemoryBlocks();
[[nodiscard]] std::vector<ValidatedMemoryBlock> GetValidatedMemoryBlocks();
void ClearPendingSharedBlocks();

}
