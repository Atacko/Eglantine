// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace FileSys {

namespace Music {
struct Progress;
}

namespace Nup {
struct PackProgress;
}

[[nodiscard]] std::optional<std::filesystem::path> TryPathFromUtf8(std::string_view text);
[[nodiscard]] bool NotifyExtractionProgress(const std::function<void(const Music::Progress&)>& callback,
                                            const Music::Progress& progress, std::string& error);
[[nodiscard]] bool NotifyExtractionProgress(const std::function<void(const Nup::PackProgress&)>& callback,
                                            const Nup::PackProgress& progress, std::string& error);

}
