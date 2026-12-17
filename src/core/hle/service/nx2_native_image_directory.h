// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <functional>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

#include "common/common_types.h"

namespace Service {

struct Nx2NativeImageInfo {
    u64 address{};
    u64 size{};
    std::array<u32, 32> descriptor{};
    u32 flags{};
};

class Nx2NativeImageDirectory {
public:
    using Resolver = std::function<std::optional<Nx2NativeImageInfo>(u32 handle)>;

    static Nx2NativeImageDirectory& Get() {
        static Nx2NativeImageDirectory directory;
        return directory;
    }

    void Add(const void* owner, Resolver resolver) {
        std::scoped_lock lock{mutex};
        resolvers.emplace_back(owner, std::move(resolver));
    }
    void Remove(const void* owner) {
        std::scoped_lock lock{mutex};
        std::erase_if(resolvers, [owner](const auto& entry) { return entry.first == owner; });
    }

    [[nodiscard]] size_t SessionCount() const {
        std::scoped_lock lock{mutex};
        return resolvers.size();
    }

    [[nodiscard]] std::optional<Nx2NativeImageInfo> Resolve(u32 handle) const {
        std::scoped_lock lock{mutex};
        for (const auto& [owner, resolver] : resolvers) {
            if (auto info = resolver(handle)) {
                return info;
            }
        }
        return std::nullopt;
    }

private:
    mutable std::mutex mutex;
    std::vector<std::pair<const void*, Resolver>> resolvers;
};

}
