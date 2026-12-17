// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/common_types.h"

enum class PerfOverlayItem : u8 {
    Stats = 0,
    Graph,
    Specs,
    Resources,
    Temps,
    Threads,
    Limiter,
};

struct PerfOverlayEntry {
    PerfOverlayItem item;
    bool enabled = true;
};

inline constexpr std::string_view PerfOverlayDefaultLayout =
    "stats,graph,-specs,resources,-temps,threads,limiter";

inline constexpr PerfOverlayItem PerfOverlayItems[] = {
    PerfOverlayItem::Stats, PerfOverlayItem::Graph,     PerfOverlayItem::Specs,
    PerfOverlayItem::Resources, PerfOverlayItem::Temps, PerfOverlayItem::Threads,
    PerfOverlayItem::Limiter,
};

inline const char* PerfOverlayItemKey(PerfOverlayItem item) {
    switch (item) {
    case PerfOverlayItem::Stats:
        return "stats";
    case PerfOverlayItem::Graph:
        return "graph";
    case PerfOverlayItem::Specs:
        return "specs";
    case PerfOverlayItem::Resources:
        return "resources";
    case PerfOverlayItem::Temps:
        return "temps";
    case PerfOverlayItem::Threads:
        return "threads";
    case PerfOverlayItem::Limiter:
        return "limiter";
    }
    return "";
}

inline std::optional<PerfOverlayItem> PerfOverlayItemFromKey(std::string_view key) {
    for (const PerfOverlayItem item : PerfOverlayItems) {
        if (key == PerfOverlayItemKey(item)) {
            return item;
        }
    }
    return std::nullopt;
}

inline bool PerfOverlayItemDefaultEnabled(PerfOverlayItem item) {
    return item != PerfOverlayItem::Specs && item != PerfOverlayItem::Temps;
}

inline std::vector<PerfOverlayEntry> ParsePerfOverlayLayout(std::string_view layout) {
    std::vector<PerfOverlayEntry> entries;
    const auto append = [&](PerfOverlayItem item, bool enabled) {
        const auto found = std::find_if(entries.begin(), entries.end(),
                                        [item](const PerfOverlayEntry& entry) {
                                            return entry.item == item;
                                        });
        if (found == entries.end()) {
            entries.push_back({item, enabled});
        }
    };

    size_t start = 0;
    while (start <= layout.size()) {
        const size_t end = layout.find(',', start);
        std::string_view token =
            layout.substr(start, end == std::string_view::npos ? end : end - start);
        while (!token.empty() && (token.front() == ' ' || token.front() == '\t')) {
            token.remove_prefix(1);
        }
        while (!token.empty() && (token.back() == ' ' || token.back() == '\t')) {
            token.remove_suffix(1);
        }
        bool enabled = true;
        if (!token.empty() && token.front() == '-') {
            enabled = false;
            token.remove_prefix(1);
        }
        if (const auto item = PerfOverlayItemFromKey(token)) {
            append(*item, enabled);
        }
        if (end == std::string_view::npos) {
            break;
        }
        start = end + 1;
    }

    for (const PerfOverlayItem item : PerfOverlayItems) {
        append(item, PerfOverlayItemDefaultEnabled(item));
    }
    return entries;
}

inline std::string SerializePerfOverlayLayout(const std::vector<PerfOverlayEntry>& entries) {
    std::string layout;
    for (const PerfOverlayEntry& entry : entries) {
        if (!layout.empty()) {
            layout.push_back(',');
        }
        if (!entry.enabled) {
            layout.push_back('-');
        }
        layout += PerfOverlayItemKey(entry.item);
    }
    return layout;
}
