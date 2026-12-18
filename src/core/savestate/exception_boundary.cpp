// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/savestate/exception_boundary.h"

#include <exception>
#include <utility>

namespace Core::SaveState {

namespace {

void RecordFailure(std::string& error, const char* text) noexcept {
    try {
        error = text;
    } catch (...) {
        error.clear();
    }
}

}

std::optional<std::jthread> TryStartWorker(std::function<void()> work) try {
    return std::jthread{std::move(work)};
} catch (...) {
    return std::nullopt;
}

bool RunCatchingExceptions(const std::function<void()>& work, std::string& error) try {
    work();
    return true;
} catch (const std::exception& failure) {
    RecordFailure(error, failure.what());
    return false;
} catch (...) {
    RecordFailure(error, "unknown exception");
    return false;
}

}
