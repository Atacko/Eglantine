// SPDX-FileCopyrightText: Copyright 2027 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <chrono>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <utility>
#include <version>

#if !defined(_MSC_VER) && __has_include(<cxxabi.h>)
#include <cxxabi.h>
#include <typeinfo>
#endif

#include "common/exception_boundary.h"
#include "common/logging.h"

namespace Common {
namespace {

std::string CurrentExceptionType() {
#if !defined(_MSC_VER) && __has_include(<cxxabi.h>)
    if (const auto* type = abi::__cxa_current_exception_type()) {
        const std::unique_ptr<char, decltype(&std::free)> name{
            abi::__cxa_demangle(type->name(), nullptr, nullptr, nullptr), std::free};
        return name ? name.get() : type->name();
    }
#endif
    return "of unknown type";
}

} // namespace

std::optional<std::string> TryGetHostTimeZone() {
#if __cpp_lib_chrono >= 201907L && !defined(MINGW)
    try {
        return std::string{std::chrono::get_tzdb().current_zone()->name()};
    } catch (const std::runtime_error& error) {
        LOG_WARNING(Common, "Could not determine system time zone: {}", error.what());
    }
#endif
    return std::nullopt;
}

[[noreturn]] void ThrowUnicodeConversionError(const char* message) {
    throw std::range_error{message};
}

void ReportUncaughtException(const std::exception_ptr& exception) {
    try {
        std::rethrow_exception(exception);
    } catch (const std::exception& error) {
        LOG_CRITICAL(Debug, "Uncaught exception {}: {}", CurrentExceptionType(), error.what());
    } catch (...) {
        LOG_CRITICAL(Debug, "Uncaught exception {}", CurrentExceptionType());
    }
}

namespace Log {

void TryAppendRingLine(std::mutex& mutex, const std::atomic<std::size_t>& capacity,
                       std::deque<RingLine>& lines, u64& next_sequence, fmt::string_view format,
                       fmt::format_args args) {
    try {
        auto text = fmt::vformat(format, args);
        if (!text.empty() && text.back() == '\n') {
            text.pop_back();
        }
        const std::scoped_lock lock{mutex};
        const auto limit = capacity.load(std::memory_order_relaxed);
        if (limit == 0) {
            return;
        }
        lines.push_back({next_sequence, std::move(text)});
        ++next_sequence;
        while (lines.size() > limit) {
            lines.pop_front();
        }
    } catch (const std::exception&) {
        // The log ring is best effort, including when memory is exhausted.
    }
}

} // namespace Log
} // namespace Common
