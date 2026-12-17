// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>

#include "common/common_funcs.h"
#include "common/common_types.h"

namespace Service::NFC {
enum class BackendType : u32 {
    None,
    Nfc,
    Nfp,
    Mifare,
};

enum class DeviceState : u32 {
    Initialized,
    SearchingForTag,
    TagFound,
    TagRemoved,
    TagMounted,
    Unavailable,
    Finalized,
};

enum class State : u32 {
    NonInitialized,
    Initialized,
};

enum class TagType : u32 {
    None = 0,
    Type1 = 1U << 0,
    Type2 = 1U << 1,
    Type3 = 1U << 2,
    Type4A = 1U << 3,
    Type4B = 1U << 4,
    Type5 = 1U << 5,
    Mifare = 1U << 6,
    All = 0xFFFFFFFF,
};

enum class PackedTagType : u8 {
    None = 0,
    Type1 = 1U << 0,
    Type2 = 1U << 1,
    Type3 = 1U << 2,
    Type4A = 1U << 3,
    Type4B = 1U << 4,
    Type5 = 1U << 5,
    Mifare = 1U << 6,
    All = 0xFF,
};

enum class NfcProtocol : u32 {
    None,
    TypeA = 1U << 0,
    TypeB = 1U << 1,
    TypeF = 1U << 2,
    All = 0xFFFFFFFFU,
};

enum class TestWaveType : u32 {
    Unknown,
};

using UniqueSerialNumber = std::array<u8, 10>;

using DeviceHandle = u64;

struct TagInfo {
    UniqueSerialNumber uuid{};
    u8 uuid_length;
    INSERT_PADDING_BYTES(0x15);
    NfcProtocol protocol;
    TagType tag_type;
    INSERT_PADDING_BYTES(0x30);
};
static_assert(sizeof(TagInfo) == 0x58, "TagInfo is an invalid size");

}
