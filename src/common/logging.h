// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: 2014 Citra Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <chrono>
#include <algorithm>
#include <string_view>
#include <type_traits>
#include <fmt/ranges.h>
#include "common/swap.h"

#if FMT_VERSION >= 80100
template <typename T>
struct fmt::formatter<T, std::enable_if_t<std::is_enum_v<T>, char>>
    : formatter<std::underlying_type_t<T>> {
    template <typename FormatContext>
    auto format(const T& value, FormatContext& ctx) const -> decltype(ctx.out()) {
        return fmt::formatter<std::underlying_type_t<T>>::format(
            static_cast<std::underlying_type_t<T>>(value), ctx);
    }
};
#endif

template <typename T, typename U>
struct fmt::formatter<SwapStructT<T, U>> {
    constexpr auto parse(format_parse_context& ctx) {
        return ctx.begin();
    }
    template <typename FormatContext>
    auto format(const SwapStructT<T, U>& reg, FormatContext& ctx) const {
        return fmt::format_to(ctx.out(), "{}", T(reg));
    }
};

#ifdef _DEBUG
#define LOG_TRACE(log_class, ...) \
    Common::Log::FmtLogMessage(Common::Log::Class::log_class, Common::Log::Level::Trace, \
       __FILE__, __LINE__, __func__, __VA_ARGS__)
#else
#define LOG_TRACE(log_class, fmt, ...) (void(0))
#endif

#define LOG_DEBUG(log_class, ...) \
    ::Common::Log::FmtLogMessage(::Common::Log::Class::log_class, ::Common::Log::Level::Debug, \
       __FILE__, __LINE__, __func__, __VA_ARGS__)
#define LOG_INFO(log_class, ...) \
    ::Common::Log::FmtLogMessage(::Common::Log::Class::log_class, ::Common::Log::Level::Info, \
       __FILE__, __LINE__, __func__, __VA_ARGS__)
#define LOG_WARNING(log_class, ...) \
    ::Common::Log::FmtLogMessage(::Common::Log::Class::log_class, ::Common::Log::Level::Warning, \
       __FILE__, __LINE__, __func__, __VA_ARGS__)
#define LOG_ERROR(log_class, ...) \
    ::Common::Log::FmtLogMessage(::Common::Log::Class::log_class, ::Common::Log::Level::Error, \
       __FILE__, __LINE__, __func__, __VA_ARGS__)
#define LOG_CRITICAL(log_class, ...) \
    ::Common::Log::FmtLogMessage(::Common::Log::Class::log_class, ::Common::Log::Level::Critical, \
       __FILE__, __LINE__, __func__, __VA_ARGS__)

namespace Common::Log {

enum class Level : u8 {
    Trace,
    Debug,
    Info,
    Warning,
    Error,
    Critical,
    Count
};

enum class Class : u8 {
#define SUB(A, B) A##_##B,
#define CLS(A) A,
#include "log_classes.inc"
#undef SUB
#undef CLS
    Count,
};

void FmtLogMessageImpl(Class log_class, Level log_level, const char* filename, unsigned int line_num, const char* function, fmt::string_view format, const fmt::format_args& args);

[[nodiscard]] bool IsLevelEnabled(Class log_class, Level log_level);

template <typename... Args>
void FmtLogMessage(Class log_class, Level log_level, const char* filename, unsigned int line_num, const char* function, fmt::format_string<Args...> format, const Args&... args) {
    FmtLogMessageImpl(log_class, log_level, filename, line_num, function, format.get(), fmt::make_format_args(args...));
}

struct Filter {
    explicit Filter(Level level = Level::Info) {
        class_levels.fill(level);
    }
    void SetClassLevel(Class log_class, Level level) {
        class_levels[std::size_t(log_class)] = level;
    }
    void ParseFilterString(std::string_view filter_view);
    [[nodiscard]] bool CheckMessage(Class log_class, Level level) const {
        return u8(level) >= u8(class_levels[std::size_t(log_class)]);
    }
    [[nodiscard]] bool IsDebug() const {
        return std::any_of(class_levels.begin(), class_levels.end(), [](const Level& l) {
            return u8(l) <= u8(Level::Debug);
        });
    }
    std::array<Level, std::size_t(Class::Count)> class_levels;
};

void Initialize();

void Start();

void Stop();

void SetGlobalFilter(const Filter& filter);
void SetColorConsoleBackendEnabled(bool enabled);

using ExternalSink = void (*)(const char* class_name, Level level, std::string_view message);
void SetExternalSink(ExternalSink sink);

}
