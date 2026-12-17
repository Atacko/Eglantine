// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/alignment.h"
#include "common/common_types.h"
#include "core/device_memory.h"
#include "core/hle/kernel/k_code_memory.h"
#include "core/hle/kernel/k_light_lock.h"
#include "core/hle/kernel/k_memory_block.h"
#include "core/hle/kernel/k_page_group.h"
#include "core/hle/kernel/k_page_table.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/kernel/slab_helpers.h"
#include "core/hle/kernel/svc_types.h"
#include "core/hle/result.h"

namespace Kernel {

KCodeMemory::KCodeMemory(KernelCore& kernel)
    : KAutoObjectWithSlabHeapAndContainer{kernel}, m_lock(kernel) {}

Result KCodeMemory::Initialize(KernelCore& kernel, Core::DeviceMemory& device_memory, KProcessAddress addr, size_t size) {
    m_owner = GetCurrentProcessPointer(kernel);

    auto& page_table = m_owner->GetPageTable();

    m_page_group.emplace(kernel, page_table.GetBlockInfoManager());

    R_TRY(page_table.LockForCodeMemory(std::addressof(*m_page_group), addr, size))

    for (const auto& block : *m_page_group) {
        std::memset(device_memory.GetPointer<void>(block.GetAddress()), 0xFF, block.GetSize());
    }

    m_owner->Open(kernel);
    m_address = addr;
    m_is_initialized = true;
    m_is_owner_mapped = false;
    m_is_mapped = false;

    R_SUCCEED();
}

void KCodeMemory::Finalize(KernelCore& kernel) {
    if (!m_is_mapped && !m_is_owner_mapped) {
        const size_t size = m_page_group->GetNumPages() * PageSize;
        m_owner->GetPageTable().UnlockForCodeMemory(m_address, size, *m_page_group);
    }

    m_page_group->Close(kernel);
    m_page_group->Finalize();

    m_owner->Close(kernel);
}

Result KCodeMemory::Map(KernelCore& kernel, KProcessAddress address, size_t size) {
    R_UNLESS(m_page_group->GetNumPages() == Common::DivideUp(size, PageSize), ResultInvalidSize);

    KScopedLightLock lk(m_lock);

    R_UNLESS(!m_is_mapped, ResultInvalidState);

    R_TRY(GetCurrentProcess(kernel).GetPageTable().MapPageGroup(
        address, *m_page_group, KMemoryState::CodeOut, KMemoryPermission::UserReadWrite));

    m_is_mapped = true;

    R_SUCCEED();
}

Result KCodeMemory::Unmap(KernelCore& kernel, KProcessAddress address, size_t size) {
    R_UNLESS(m_page_group->GetNumPages() == Common::DivideUp(size, PageSize), ResultInvalidSize);

    KScopedLightLock lk(m_lock);

    R_TRY(GetCurrentProcess(kernel).GetPageTable().UnmapPageGroup(address, *m_page_group,
                                                                    KMemoryState::CodeOut));

    m_is_mapped = false;

    R_SUCCEED();
}

Result KCodeMemory::MapToOwner(KernelCore& kernel, KProcessAddress address, size_t size, Svc::MemoryPermission perm) {
    R_UNLESS(m_page_group->GetNumPages() == Common::DivideUp(size, PageSize), ResultInvalidSize);

    KScopedLightLock lk(m_lock);

    R_UNLESS(!m_is_owner_mapped, ResultInvalidState);

    KMemoryPermission k_perm{};
    switch (perm) {
    case Svc::MemoryPermission::Read:
        k_perm = KMemoryPermission::UserRead;
        break;
    case Svc::MemoryPermission::ReadExecute:
        k_perm = KMemoryPermission::UserReadExecute;
        break;
    default:
        UNREACHABLE();
    }

    R_TRY(m_owner->GetPageTable().MapPageGroup(address, *m_page_group, KMemoryState::GeneratedCode,
                                               k_perm));

    m_is_owner_mapped = true;

    R_SUCCEED();
}

Result KCodeMemory::UnmapFromOwner(KernelCore& kernel, KProcessAddress address, size_t size) {
    R_UNLESS(m_page_group->GetNumPages() == Common::DivideUp(size, PageSize), ResultInvalidSize);

    KScopedLightLock lk(m_lock);

    R_TRY(m_owner->GetPageTable().UnmapPageGroup(address, *m_page_group,
                                                 KMemoryState::GeneratedCode));

    m_is_owner_mapped = false;

    R_SUCCEED();
}

}
