// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <optional>
#include <span>
#include <vector>

#include "common/common_types.h"

namespace Core::NvnHle {

class SdkDeviceInfo {
public:
    [[nodiscard]] static std::optional<SdkDeviceInfo> Read(std::span<const u8> image,
                                                            bool standalone = false);

    [[nodiscard]] std::optional<s32> Get(u32 item) const;

    [[nodiscard]] u32 ConstantCount() const {
        return constants;
    }
    [[nodiscard]] u64 SwitchAddress() const {
        return outer_switch;
    }

private:
    struct Entry {
        bool known{};
        s32 value{};
    };
    std::vector<Entry> entries;
    bool has_complete_table{true};
    u32 constants{};
    u64 outer_switch{};
};

}
