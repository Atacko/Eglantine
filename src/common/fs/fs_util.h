// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <concepts>
#include <filesystem>
#include <span>
#include <string>

#include "common/common_types.h"

namespace Common::FS {

template <typename T>
concept IsChar = std::same_as<T, char>;

[[nodiscard]] std::u8string ToU8String(std::string_view utf8_string);

[[nodiscard]] std::u8string BufferToU8String(std::span<const u8> buffer);

[[nodiscard]] std::u8string_view BufferToU8StringView(std::span<const u8> buffer);

[[nodiscard]] std::string ToUTF8String(std::u8string_view u8_string);

[[nodiscard]] std::string BufferToUTF8String(std::span<const u8> buffer);

[[nodiscard]] std::string_view BufferToUTF8StringView(std::span<const u8> buffer);

[[nodiscard]] std::string PathToUTF8String(const std::filesystem::path& path);

}
