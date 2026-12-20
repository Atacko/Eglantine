// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <type_traits>
#include "core/file_sys/errors.h"
#include "core/file_sys/fssystem/fssystem_bucket_tree.h"
#include "core/file_sys/fssystem/fssystem_bucket_tree_utils.h"

namespace FileSys {

template <typename EntryType>
Result BucketTree::ScanContinuousReading(ContinuousReadingInfo* out_info,
                                         const ContinuousReadingParam<EntryType>& param) const {
    static_assert(std::is_trivial_v<ContinuousReadingParam<EntryType>>);

    ASSERT(this->IsInitialized());
    ASSERT(out_info != nullptr);
    ASSERT(m_entry_size == sizeof(EntryType));

    out_info->Reset();

    R_SUCCEED_IF(param.size == 0);

    R_SUCCEED_IF(param.entry.IsFragment());

    auto entry = param.entry;
    auto cur_offset = param.offset;
    R_UNLESS(entry.GetVirtualOffset() <= cur_offset, ResultOutOfRange);

    std::vector<char> pool(m_node_size);
    s64 entry_storage_size = m_entry_storage->GetSize();

    u8* buffer = reinterpret_cast<u8*>(pool.data());
    const auto ofs = param.entry_set.index * s64(m_node_size);
    R_UNLESS(m_node_size + ofs <= size_t(entry_storage_size),
                ResultInvalidBucketTreeNodeEntryCount);

    m_entry_storage->Read(buffer, m_node_size, ofs);

    const auto end_offset = cur_offset + s64(param.size);
    s64 phys_offset = entry.GetPhysicalOffset();

    s64 merge_size = 0;
    s64 readable_size = 0;
    bool merged = false;

    auto entry_index = param.entry_index;
    for (const auto entry_count = param.entry_set.count; entry_index < entry_count; ++entry_index) {
        if (end_offset <= cur_offset) {
            break;
        }

        const auto entry_offset = entry.GetVirtualOffset();
        R_UNLESS(entry_offset <= cur_offset, ResultInvalidIndirectEntryOffset);

        EntryType next_entry = {};
        s64 next_entry_offset;

        if (entry_index + 1 < entry_count) {
            const auto offset = impl::GetBucketTreeEntryOffset(0, m_entry_size, entry_index + 1);
            std::memcpy(std::addressof(next_entry), buffer + offset, m_entry_size);

            next_entry_offset = next_entry.GetVirtualOffset();
            R_UNLESS(param.offsets.IsInclude(next_entry_offset), ResultInvalidIndirectEntryOffset);
        } else {
            next_entry_offset = param.entry_set.offset;
        }

        R_UNLESS(cur_offset < next_entry_offset, ResultInvalidIndirectEntryOffset);

        const auto data_size = next_entry_offset - cur_offset;
        ASSERT(data_size > 0);

        const auto remaining_size = end_offset - cur_offset;
        const size_t read_size = static_cast<size_t>(std::min(data_size, remaining_size));
        ASSERT(read_size <= param.size);

        if (entry.IsFragment()) {
            if (EntryType::FragmentSizeMax <= read_size || remaining_size <= data_size) {
                break;
            }

            merge_size += read_size;
        } else {
            if (phys_offset != entry.GetPhysicalOffset()) {
                break;
            }

            readable_size += merge_size + read_size;
            ASSERT(readable_size <= static_cast<s64>(param.size));

            merged |= merge_size > 0;
            merge_size = 0;
        }

        cur_offset += read_size;
        ASSERT(cur_offset <= end_offset);

        phys_offset += next_entry_offset - entry_offset;
        entry = next_entry;
    }

    if (merged) {
        out_info->SetReadSize(static_cast<size_t>(readable_size));
    }
    out_info->SetSkipCount(entry_index - param.entry_index);

    R_SUCCEED();
}

template <typename EntryType>
Result BucketTree::Visitor::ScanContinuousReading(ContinuousReadingInfo* out_info, s64 offset,
                                                  size_t size) const {
    static_assert(std::is_trivial_v<EntryType>);
    ASSERT(this->IsValid());

    ContinuousReadingParam<EntryType> param = {
        .offset = offset,
        .size = size,
        .entry_set = m_entry_set.header,
        .entry_index = m_entry_index,
        .offsets{},
        .entry{},
    };
    std::memcpy(std::addressof(param.offsets), std::addressof(m_offsets),
                sizeof(BucketTree::Offsets));
    std::memcpy(std::addressof(param.entry), m_entry, sizeof(EntryType));

    R_RETURN(m_tree->ScanContinuousReading<EntryType>(out_info, param));
}

}
