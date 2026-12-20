// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <memory>
#include <vector>

#include "common/common_types.h"

namespace VideoCommon::Nvn {

class GuestMemory;

struct SubmitRangeHash {
    u64 address{};
    u64 size{};
    u64 hash{};
};

using SubmitHashList = std::vector<SubmitRangeHash>;

inline constexpr u64 SUBMIT_HASH_MAX_BINDING = 4 * 1024 * 1024;
inline constexpr u64 SUBMIT_HASH_MAX_TOTAL = 64 * 1024 * 1024;

[[nodiscard]] u64 HashBytes(const u8* data, u64 size);
[[nodiscard]] bool HashGuestRange(GuestMemory& memory, u64 address, u64 size, u64& hash);
[[nodiscard]] std::shared_ptr<const SubmitHashList> CaptureSubmitHashes(
    const std::vector<std::vector<u64>>& lists, GuestMemory& memory);
[[nodiscard]] bool FindSubmitHash(const SubmitHashList& list, u64 address, u64 size, u64& hash);

}
