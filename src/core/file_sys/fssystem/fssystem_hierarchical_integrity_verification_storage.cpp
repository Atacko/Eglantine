// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "core/file_sys/fssystem/fssystem_hierarchical_integrity_verification_storage.h"
#include "core/file_sys/vfs/vfs_offset.h"

namespace FileSys {

HierarchicalIntegrityVerificationStorage::HierarchicalIntegrityVerificationStorage()
    : m_data_size(-1) {
    for (size_t i = 0; i < MaxLayers - 1; i++) {
        m_verify_storages[i] = std::make_shared<IntegrityVerificationStorage>();
    }
}

Result HierarchicalIntegrityVerificationStorage::Initialize(
    const HierarchicalIntegrityVerificationInformation& info,
    HierarchicalStorageInformation storage, int max_data_cache_entries, int max_hash_cache_entries,
    s8 buffer_level) {
    ASSERT(IntegrityMinLayerCount <= info.max_layers && info.max_layers <= IntegrityMaxLayerCount);

    m_max_layers = info.max_layers;

    m_verify_storages[0]->Initialize(storage[HierarchicalStorageInformation::MasterStorage],
                                     storage[HierarchicalStorageInformation::Layer1Storage],
                                     static_cast<s64>(1) << info.info[0].block_order, HashSize,
                                     false);

    ON_RESULT_FAILURE {
        m_verify_storages[0]->Finalize();
        m_data_size = -1;
    };

    m_buffer_storages[0] = m_verify_storages[0];
    R_UNLESS(m_buffer_storages[0] != nullptr, ResultAllocationMemoryFailedAllocateShared);

    s32 level = 0;

    ON_RESULT_FAILURE_2 {
        m_verify_storages[level + 1]->Finalize();
        for (; level > 0; --level) {
            m_buffer_storages[level].reset();
            m_verify_storages[level]->Finalize();
        }
    };

    for (; level < m_max_layers - 3; ++level) {
        auto buffer_storage =
            std::make_shared<OffsetVfsFile>(m_buffer_storages[level], info.info[level].size, 0);
        m_verify_storages[level + 1]->Initialize(
            std::move(buffer_storage), storage[level + 2],
            static_cast<s64>(1) << info.info[level + 1].block_order,
            static_cast<s64>(1) << info.info[level].block_order, false);

        m_buffer_storages[level + 1] = m_verify_storages[level + 1];
        R_UNLESS(m_buffer_storages[level + 1] != nullptr,
                 ResultAllocationMemoryFailedAllocateShared);
    }

    {
        auto buffer_storage =
            std::make_shared<OffsetVfsFile>(m_buffer_storages[level], info.info[level].size, 0);
        m_verify_storages[level + 1]->Initialize(
            std::move(buffer_storage), storage[level + 2],
            static_cast<s64>(1) << info.info[level + 1].block_order,
            static_cast<s64>(1) << info.info[level].block_order, true);

        m_buffer_storages[level + 1] = m_verify_storages[level + 1];
        R_UNLESS(m_buffer_storages[level + 1] != nullptr,
                 ResultAllocationMemoryFailedAllocateShared);
    }

    m_data_size = info.info[level + 1].size;

    R_SUCCEED();
}

void HierarchicalIntegrityVerificationStorage::Finalize() {
    if (m_data_size >= 0) {
        m_data_size = 0;

        for (s32 level = m_max_layers - 2; level >= 0; --level) {
            m_buffer_storages[level].reset();
            m_verify_storages[level]->Finalize();
        }

        m_data_size = -1;
    }
}

size_t HierarchicalIntegrityVerificationStorage::Read(u8* buffer, size_t size,
                                                      size_t offset) const {
    ASSERT(m_data_size >= 0);

    if (size == 0) {
        return size;
    }

    ASSERT(buffer != nullptr);

    return m_buffer_storages[m_max_layers - 2]->Read(buffer, size, offset);
}

size_t HierarchicalIntegrityVerificationStorage::GetSize() const {
    ASSERT(m_data_size >= 0);
    return m_data_size;
}

}
