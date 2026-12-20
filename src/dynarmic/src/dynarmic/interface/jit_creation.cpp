// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <exception>
#include <string_view>

#include "common/logging.h"
#include "dynarmic/interface/jit_creation.h"

namespace Dynarmic {
namespace {

template <typename Config, typename Jit>
bool TryCreate(const Config& config, std::optional<Jit>& output, std::string_view architecture) {
    try {
        output.emplace(config);
        return true;
    } catch (const std::exception& error) {
        LOG_ERROR(Core_ARM, "Dynarmic {} initialization failed: {}", architecture, error.what());
        return false;
    }
}

}

bool TryCreateJit(const A32::UserConfig& config, std::optional<A32::Jit>& output) {
    return TryCreate(config, output, "A32");
}

bool TryCreateJit(const A64::UserConfig& config, std::optional<A64::Jit>& output) {
    return TryCreate(config, output, "A64");
}

}
