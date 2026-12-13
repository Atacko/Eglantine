// SPDX-FileCopyrightText: Copyright 2027 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <deque>
#include <exception>
#include <mutex>
#include <optional>
#include <string>
#include <fmt/format.h>

#include "common/log_ring.h"

namespace Common {

std::optional<std::string> TryGetHostTimeZone();
[[noreturn]] void ThrowUnicodeConversionError(const char* message);
void ReportUncaughtException(const std::exception_ptr& exception);

namespace Log {

void TryAppendRingLine(std::mutex& mutex, const std::atomic<std::size_t>& capacity,
                       std::deque<RingLine>& lines, u64& next_sequence, fmt::string_view format,
                       fmt::format_args args);

} // namespace Log
} // namespace Common
