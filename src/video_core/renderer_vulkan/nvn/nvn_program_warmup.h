// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <compare>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "video_core/renderer_vulkan/nvn/nvn_pipeline_cache.h"

namespace Vulkan::Nvn::Detail {

/// The guest often creates a program seconds before it records the first draw.
/// Learn common render states from this title's shader interfaces. The result
/// is only a hint for warming Vulkan libraries, never a pipeline lookup key.
class ProgramWarmup {
public:
    using Stages = std::array<StageProgram, STAGE_COUNT>;

    struct Recipe {
        GraphicsFixedState state;
        RenderPassKey targets;
    };

    struct Work {
        StageProgram vertex;
        StageProgram fragment;
        std::shared_ptr<const void> owner;
        Recipe recipe;
    };

    void Observe(const GraphicsRequest& request);
    void Enqueue(const Stages& stages, const std::shared_ptr<const void>& owner);
    [[nodiscard]] std::optional<Work> Next();

    [[nodiscard]] bool Ready() const {
        return !pending.empty() && !by_vertex.empty();
    }

private:
    static constexpr size_t MAX_OBSERVATIONS = 16384;
    static constexpr size_t MAX_CANDIDATES = 4096;
    static constexpr size_t MAX_ATTEMPTS = 2048;
    static constexpr size_t MAX_CHOICES = 8;
    static constexpr size_t SCAN_LIMIT = 64;

    // Keep the fragment output mask in both keys. A depth-only pass and a colour
    // pass can use identical meshes and still need completely different libraries.
    template <size_t N>
    struct Interface {
        std::array<u8, N> inputs;
        u32 colors;
        u32 depth_and_mask;

        auto operator<=>(const Interface&) const = default;
    };
    struct Signature {
        Interface<16> vertex;
        Interface<32> fragment;
    };

    struct Choice {
        Recipe recipe;
        size_t uses{};
    };
    template <size_t N>
    using Profiles = std::map<Interface<N>, std::vector<Choice>>;
    using Program = std::pair<u64, u64>;

    struct Candidate {
        StageProgram vertex;
        StageProgram fragment;
        std::weak_ptr<const void> owner;
    };

    [[nodiscard]] static bool IsPair(const Stages& stages);
    [[nodiscard]] static Signature Describe(const StageProgram& vertex,
                                            const StageProgram& fragment);
    [[nodiscard]] static Interface<16> Locations(Interface<16> key);
    static void Record(std::vector<Choice>& choices, const GraphicsRequest& request);
    [[nodiscard]] std::optional<Recipe> Find(const Signature& signature) const;

    Profiles<16> by_vertex;
    Profiles<16> by_location;
    Profiles<32> by_fragment;
    std::set<Program> observed;
    std::set<Program> attempted;
    std::deque<Candidate> pending;
};

} // namespace Vulkan::Nvn::Detail
