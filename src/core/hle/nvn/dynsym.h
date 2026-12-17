// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/common_types.h"

namespace Core::NvnHle {

struct DynsymLayout {
    u64 symtab{};
    u64 strtab{};
    u64 entry_size{};
};

[[nodiscard]] bool ProbeDynsym(std::span<const u8> image, DynsymLayout& layout);

struct DynsymHit {
    std::string name;
    u64 value{};
    u64 size{};
};

[[nodiscard]] std::vector<DynsymHit> FindDynsymHits(std::span<const u8> image,
                                                    bool (*wanted)(std::string_view));

size_t RewriteSymbolValues(std::span<u8> image,
                           const std::map<std::string, u64, std::less<>>& new_values);

}
