// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/file_sys/extraction_boundary.h"

#include <exception>

#include "common/fs/fs_util.h"
#include "common/logging.h"

namespace FileSys {
namespace {

template <typename Progress>
bool Notify(const std::function<void(const Progress&)>& callback, const Progress& progress,
            std::string& error) try {
    if (callback) {
        callback(progress);
    }
    return true;
} catch (const std::exception& failure) {
    error = failure.what();
    return false;
} catch (...) {
    error = "progress callback failed";
    return false;
}

}

std::optional<std::filesystem::path> TryPathFromUtf8(std::string_view text) try {
    return std::filesystem::path{Common::FS::ToU8String(text)};
} catch (const std::exception& error) {
    LOG_WARNING(Loader, "Could not convert an extraction path: {}", error.what());
    return std::nullopt;
}

bool NotifyExtractionProgress(const std::function<void(const Music::Progress&)>& callback,
                              const Music::Progress& progress, std::string& error) {
    return Notify(callback, progress, error);
}

bool NotifyExtractionProgress(const std::function<void(const Nup::PackProgress&)>& callback,
                              const Nup::PackProgress& progress, std::string& error) {
    return Notify(callback, progress, error);
}

}
