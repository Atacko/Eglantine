// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/common_types.h"

namespace Core::NvnHle {

[[nodiscard]] u32 SdkImageWord(std::span<const u8> image, u64 offset);
[[nodiscard]] u64 SdkImageU64(std::span<const u8> image, u64 offset);

[[nodiscard]] std::vector<u64> FindSdkImplTables(std::span<const u8> image,
                                                 std::span<const std::string> proc_names);

[[nodiscard]] std::optional<u64> SdkImplOffset(std::span<const u8> image,
                                               std::span<const std::string> proc_names,
                                               std::span<const u64> tables, std::string_view name);

[[nodiscard]] u32 SdkBufferPoolOffset(std::span<const u8> image, u64 address);

[[nodiscard]] bool SdkTextureHandleNullForTextureZero(std::span<const u8> image, u64 address);

}
