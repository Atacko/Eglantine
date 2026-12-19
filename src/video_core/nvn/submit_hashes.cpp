// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

#include "common/cityhash.h"
#include "video_core/nvn/guest_memory.h"
#include "video_core/nvn/record.h"
#include "video_core/nvn/submit_hashes.h"

namespace VideoCommon::Nvn {
namespace {

constexpr size_t HashChunk = 64 * 1024;

u64 IndexBytes(u32 type) {
    return type == 0 ? 1 : (type == 1 ? 2 : 4);
}

void AddRange(std::vector<std::pair<u64, u64>>& ranges, u64 address, u64 size) {
    if (address == 0 || size == 0 || size > SUBMIT_HASH_MAX_BINDING) {
        return;
    }
    ranges.emplace_back(address, size);
}

void CollectBuffers(std::vector<std::pair<u64, u64>>& ranges, const RecordHeader* header,
                    bool uniform, bool vertex) {
    if (uniform || !vertex) {
        if (RecordPayloadSize(header) < sizeof(BindBuffersPayload)) {
            return;
        }
        const auto* payload = RecordPayload<BindBuffersPayload>(header);
        const u32 available = static_cast<u32>(
            (RecordPayloadSize(header) - sizeof(BindBuffersPayload)) / sizeof(BufferRange));
        const BufferRange* bound = TrailingArray<BufferRange>(payload);
        const u32 count = (std::min)(payload->count, available);
        for (u32 i = 0; i < count; ++i) {
            u64 size = bound[i].size;
            if (uniform) {
                size = (size + 0xFF) & ~u64{0xFF};
            }
            AddRange(ranges, bound[i].address, size);
        }
        return;
    }
    if (RecordPayloadSize(header) < sizeof(BindVertexBuffersPayload)) {
        return;
    }
    const auto* payload = RecordPayload<BindVertexBuffersPayload>(header);
    const u32 available = static_cast<u32>(
        (RecordPayloadSize(header) - sizeof(BindVertexBuffersPayload)) / sizeof(BufferRange));
    const BufferRange* bound = TrailingArray<BufferRange>(payload);
    const u32 count = (std::min)(payload->count, available);
    for (u32 i = 0; i < count; ++i) {
        AddRange(ranges, bound[i].address, bound[i].size);
    }
}

}

u64 HashBytes(const u8* data, u64 size) {
    return Common::CityHash64(reinterpret_cast<const char*>(data), size);
}

bool HashGuestRange(GuestMemory& memory, u64 address, u64 size, u64& hash) {
    if (address == 0 || size == 0) {
        return false;
    }
    std::array<u8, HashChunk> chunk{};
    u64 value = 0;
    for (u64 offset = 0; offset < size;) {
        const size_t count = static_cast<size_t>((std::min<u64>)(chunk.size(), size - offset));
        if (!memory.Read(address + offset, chunk.data(), count)) {
            return false;
        }
        value = Common::CityHash64WithSeed(reinterpret_cast<const char*>(chunk.data()), count,
                                           value);
        offset += count;
    }
    hash = value;
    return true;
}

std::shared_ptr<const SubmitHashList> CaptureSubmitHashes(
    const std::vector<std::vector<u64>>& lists, GuestMemory& memory) {
    std::vector<std::pair<u64, u64>> ranges;
    for (const std::vector<u64>& list : lists) {
        RecordReader reader{list.data(), list.size()};
        while (const RecordHeader* header = reader.Next()) {
            switch (RecordOp(header)) {
            case Op::BindUniformBuffers:
                CollectBuffers(ranges, header, true, false);
                break;
            case Op::BindStorageBuffers:
                CollectBuffers(ranges, header, false, false);
                break;
            case Op::BindVertexBuffers:
                CollectBuffers(ranges, header, false, true);
                break;
            case Op::DrawIndexed: {
                if (RecordPayloadSize(header) < sizeof(DrawIndexedPayload)) {
                    break;
                }
                const auto* payload = RecordPayload<DrawIndexedPayload>(header);
                if (payload->indirect == 0 && payload->count_address == 0 && payload->count != 0) {
                    AddRange(ranges, payload->index_address,
                             u64{payload->count} * IndexBytes(payload->index_type));
                }
                break;
            }
            default:
                break;
            }
        }
    }
    std::sort(ranges.begin(), ranges.end());
    ranges.erase(std::unique(ranges.begin(), ranges.end()), ranges.end());
    auto out = std::make_shared<SubmitHashList>();
    u64 total = 0;
    for (const auto& [address, size] : ranges) {
        if (total + size > SUBMIT_HASH_MAX_TOTAL) {
            break;
        }
        u64 hash = 0;
        if (!HashGuestRange(memory, address, size, hash)) {
            continue;
        }
        out->push_back({address, size, hash});
        total += size;
    }
    if (out->empty()) {
        return nullptr;
    }
    return out;
}

bool FindSubmitHash(const SubmitHashList& list, u64 address, u64 size, u64& hash) {
    const auto it = std::lower_bound(
        list.begin(), list.end(), address,
        [](const SubmitRangeHash& range, u64 value) { return range.address < value; });
    for (auto current = it; current != list.end() && current->address == address; ++current) {
        if (current->size == size) {
            hash = current->hash;
            return true;
        }
    }
    return false;
}

}
