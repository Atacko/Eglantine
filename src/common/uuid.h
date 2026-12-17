// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <functional>
#include <span>
#include <string>
#include <type_traits>

#include "common/common_types.h"

namespace Common {

struct UUID {
    std::array<u8, 0x10> uuid;

    constexpr UUID() = default;

    constexpr explicit UUID(const std::array<u8, 16>& uuid_) : uuid{uuid_} {}

    explicit UUID(std::string_view uuid_string);

    constexpr bool IsValid() const {
        return uuid != std::array<u8, 0x10>{};
    }

    constexpr bool IsInvalid() const {
        return !IsValid();
    }

    std::string RawString() const;

    std::string FormattedString() const;

    size_t Hash() const noexcept;

    u128 AsU128() const;

    static constexpr UUID MakeDefault() {
        return UUID{
            {'E', 'd', 'e', 'n', ' ', 'D', 'e', 'f', 'a', 'u', 'l', 't', ' ', 'U', 'I', 'D'},
        };
    }

    [[nodiscard]] static UUID MakeRandom();

    [[nodiscard]] static UUID MakeRandomWithSeed(u32 seed);

    [[nodiscard]] static UUID MakeRandomRFC4122V4();

    [[nodiscard]] static UUID MakeRFC4122V5(std::span<u8, 16> sha1);

    friend constexpr bool operator==(const UUID& lhs, const UUID& rhs) = default;
};
static_assert(sizeof(UUID) == 0x10, "UUID has incorrect size.");
static_assert(std::is_trivial_v<UUID>);

constexpr UUID InvalidUUID = {};

}

namespace std {

template <>
struct hash<Common::UUID> {
    size_t operator()(const Common::UUID& uuid) const noexcept {
        return uuid.Hash();
    }
};

}
