// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/launch_timestamp_cache_json.h"

#include <cstdlib>

#include <fmt/format.h>
#include <nlohmann/json.hpp>

#include "common/logging.h"
#include "common/string_util.h"

namespace Core::LaunchTimestampCache {

void ParseCache(std::string_view data, CacheMap& timestamps, CountMap& counts) {
    try {
        const auto json = nlohmann::json::parse(data, nullptr, false);
        if (json.is_discarded()) {
            LOG_WARNING(Core, "Failed to parse launch timestamp cache: invalid JSON");
            return;
        }
        if (!json.is_object()) {
            return;
        }
        for (auto it = json.begin(); it != json.end(); ++it) {
            const auto& key_str = it.key();
            const auto& value = it.value();
            u64 key{};
            if (Common::ParseNumberPrefix(key_str.c_str(), key, std::strtoull, 16) != std::errc{}) {
                continue;
            }
            if (value.is_object()) {
                if (value.contains("timestamp") && value["timestamp"].is_number_integer()) {
                    timestamps[key] = value["timestamp"].get<s64>();
                }
                if (value.contains("launch_count") && value["launch_count"].is_number_unsigned()) {
                    counts[key] = value["launch_count"].get<u64>();
                }
            } else if (value.is_number_integer()) {
                timestamps[key] = value.get<s64>();
            }
        }
    } catch (const std::exception& e) {
        LOG_WARNING(Core, "Failed to parse launch timestamp cache: {}", e.what());
    }
}

std::optional<std::string> SerializeCache(const CacheMap& timestamps, const CountMap& counts) try {
    nlohmann::json json = nlohmann::json::object();
    for (const auto& [key, value] : timestamps) {
        nlohmann::json entry = nlohmann::json::object();
        entry["timestamp"] = value;
        const auto count_it = counts.find(key);
        entry["launch_count"] = count_it != counts.end() ? count_it->second : 0;
        json[fmt::format("{:016X}", key)] = entry;
    }

    return json.dump(4);
} catch (const std::exception& error) {
    LOG_WARNING(Core, "Failed to serialize launch timestamp cache: {}", error.what());
    return std::nullopt;
}

}
