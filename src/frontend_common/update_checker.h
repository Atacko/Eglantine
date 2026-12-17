// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// Copyright Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version

#pragma once

#include <array>
#include <compare>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include "common/common_types.h"
#include "common/net/net.h"
#include "common/scm_rev.h"
#include "common/settings_enums.h"

namespace UpdateChecker {

enum class Channel { Stable, ReleaseCandidate, Daily };

struct Version {
    std::array<u64, 3> core{};
    u64 rc{};

    constexpr std::strong_ordering operator<=>(const Version& other) const {
        if (const auto order = core <=> other.core; order != 0) {
            return order;
        }
        if ((rc == 0) != (other.rc == 0)) {
            return rc == 0 ? std::strong_ordering::greater : std::strong_ordering::less;
        }
        return rc <=> other.rc;
    }
    constexpr bool operator==(const Version&) const = default;
};

constexpr std::optional<Version> ParseTag(std::string_view tag) {
    const auto number = [&tag](u64& out) {
        std::size_t digits = 0;
        out = 0;
        while (digits < tag.size() && tag[digits] >= '0' && tag[digits] <= '9') {
            if (out > (~u64{0} - 9) / 10) {
                return false;
            }
            out = out * 10 + static_cast<u64>(tag[digits] - '0');
            ++digits;
        }
        if (digits == 0 || (digits > 1 && tag[0] == '0')) {
            return false;
        }
        tag.remove_prefix(digits);
        return true;
    };
    const auto consume = [&tag](std::string_view prefix) {
        if (!tag.starts_with(prefix)) {
            return false;
        }
        tag.remove_prefix(prefix.size());
        return true;
    };

    Version version;
    if (!consume("v") || !number(version.core[0]) || !consume(".") || !number(version.core[1]) ||
        !consume(".") || !number(version.core[2])) {
        return std::nullopt;
    }
    if (!tag.empty()) {
        if (!consume("-rc") || !number(version.rc) || version.rc == 0 || !tag.empty()) {
            return std::nullopt;
        }
    }
    return version;
}

constexpr std::optional<u32> ParseDailyTag(std::string_view tag) {
    constexpr std::string_view prefix = "daily-";
    if (!tag.starts_with(prefix) || tag.size() != prefix.size() + 8) {
        return std::nullopt;
    }
    tag.remove_prefix(prefix.size());
    u32 date = 0;
    for (const char c : tag) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        date = date * 10 + static_cast<u32>(c - '0');
    }
    const u32 month = date / 100 % 100;
    const u32 day = date % 100;
    if (month < 1 || month > 12 || day < 1 || day > 31) {
        return std::nullopt;
    }
    return date;
}

std::optional<Channel> ChannelOfTag(std::string_view tag);

std::string_view BuildTag();

std::optional<Channel> BuildChannel();

enum class Failure { None, NotReleaseBuild, RateLimited, Http, Network };

struct CheckResult {
    std::optional<Common::Net::Release> update;
    Failure failure{Failure::None};
    int status{};
};

Failure ClassifyFailure(int status);

bool IsChannelSwitch(std::string_view current_tag, std::string_view tag);

std::vector<std::string> RankUpdates(std::span<const Common::Net::Tag> tags,
                                     std::string_view current_tag, std::string_view current_commit,
                                     Channel channel);

std::optional<Common::Net::Release> SelectUpdate(
    std::span<const Common::Net::Release> releases, std::string_view current_tag,
    std::string_view current_commit, Channel channel, std::string_view platform,
    Common::Net::LinuxPackage package = Common::Net::LinuxPackage::Any);

std::string DownloadPlatform(Settings::UpdateVariant variant,
                             std::string_view build_platform = Common::g_build_release_platform);

Channel ChannelOfSetting(Settings::UpdateChannel setting);

Settings::UpdateVariant ThisBuildVariant(
    std::string_view build_platform = Common::g_build_release_platform);

CheckResult Check(Channel channel, std::string_view platform = Common::g_build_release_platform);

std::optional<Common::Net::Release> GetUpdate();

}
