// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "core/hle/kernel/k_handle_table.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/kernel/kernel.h"

namespace Kernel {

void KHandleTable::Finalize(KernelCore& kernel) {
    u16 saved_table_size = 0;
    {
        KScopedDisableDispatch dd{kernel};
        KScopedSpinLock lk(m_lock);

        std::swap(m_table_size, saved_table_size);
    }

    for (size_t i = 0; i < saved_table_size; i++)
        if (KAutoObject* obj = m_objects[i]; obj != nullptr)
            obj->Close(kernel);
}

bool KHandleTable::Remove(KernelCore& kernel, Handle handle) {
    if (Svc::IsPseudoHandle(handle)) [[unlikely]] {
        return false;
    }

    const auto handle_pack = HandlePack(handle);
    if (handle_pack.reserved != 0) [[unlikely]] {
        return false;
    }

    KAutoObject* obj = nullptr;
    {
        KScopedDisableDispatch dd{kernel};
        KScopedSpinLock lk(m_lock);

        if (this->IsValidHandle(handle)) [[likely]] {
            const auto index = handle_pack.index;

            obj = m_objects[index];
            this->FreeEntry(index);
        } else {
            return false;
        }
    }

    kernel.UnregisterInUseObject(obj);
    obj->Close(kernel);
    return true;
}

Result KHandleTable::Add(KernelCore& kernel, Handle* out_handle, KAutoObject* obj) {
    KScopedDisableDispatch dd{kernel};
    KScopedSpinLock lk(m_lock);

    R_UNLESS(m_count < m_table_size, ResultOutOfHandles);

    {
        const auto linear_id = this->AllocateLinearId();
        const auto index = this->AllocateEntry();

        m_entry_infos[index].linear_id = linear_id;
        m_objects[index] = obj;

        obj->Open(kernel);

        *out_handle = EncodeHandle(static_cast<u16>(index), linear_id);
    }

    R_SUCCEED();
}

KScopedAutoObject<KAutoObject> KHandleTable::GetObjectForIpc(KernelCore& kernel, Handle handle, KThread* cur_thread) const {
    ASSERT(cur_thread != nullptr);
    if (handle == Svc::PseudoHandle::CurrentProcess) {
        auto* const cur_process = cur_thread->GetOwnerProcess();
        ASSERT(cur_process != nullptr);
        return {kernel, cur_process};
    }
    if (handle == Svc::PseudoHandle::CurrentThread) {
        return {kernel, cur_thread};
    }
    return GetObjectForIpcWithoutPseudoHandle(kernel, handle);
}

Result KHandleTable::Reserve(KernelCore& kernel, Handle* out_handle) {
    KScopedDisableDispatch dd{kernel};
    KScopedSpinLock lk(m_lock);

    R_UNLESS(m_count < m_table_size, ResultOutOfHandles);

    *out_handle = EncodeHandle(static_cast<u16>(this->AllocateEntry()), this->AllocateLinearId());
    R_SUCCEED();
}

void KHandleTable::Unreserve(KernelCore& kernel, Handle handle) {
    KScopedDisableDispatch dd{kernel};
    KScopedSpinLock lk(m_lock);

    const auto handle_pack = HandlePack(handle);
    const auto index = handle_pack.index;
    const auto linear_id = handle_pack.linear_id;
    const auto reserved = handle_pack.reserved;
    ASSERT(reserved == 0);
    ASSERT(linear_id != 0);

    if (index < m_table_size) [[likely]] {
        ASSERT(m_objects[index] == nullptr);
        this->FreeEntry(index);
    }
}

void KHandleTable::Register(KernelCore& kernel, Handle handle, KAutoObject* obj) {
    KScopedDisableDispatch dd{kernel};
    KScopedSpinLock lk(m_lock);

    const auto handle_pack = HandlePack(handle);
    const auto index = handle_pack.index;
    const auto linear_id = handle_pack.linear_id;
    const auto reserved = handle_pack.reserved;
    ASSERT(reserved == 0);
    ASSERT(linear_id != 0);

    if (index < m_table_size) [[likely]] {
        ASSERT(m_objects[index] == nullptr);

        m_entry_infos[index].linear_id = static_cast<u16>(linear_id);
        m_objects[index] = obj;

        obj->Open(kernel);
    }
}

}
