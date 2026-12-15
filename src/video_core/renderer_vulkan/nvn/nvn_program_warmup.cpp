// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <cstring>

#include "shader_recompiler/program_header.h"
#include "video_core/renderer_vulkan/nvn/nvn_program_warmup.h"

namespace Vulkan::Nvn::Detail {

bool ProgramWarmup::IsPair(const Stages& stages) {
    const auto valid = [](const StageProgram& stage) {
        return stage.hash && stage.control && stage.code &&
               stage.code->size() >= sizeof(Shader::ProgramHeader);
    };
    return valid(stages[STAGE_VERTEX]) && valid(stages[STAGE_FRAGMENT]) &&
           std::none_of(stages.begin() + 2, stages.end(),
                        [](const StageProgram& stage) { return stage.hash != 0; });
}

ProgramWarmup::Signature ProgramWarmup::Describe(const StageProgram& vertex,
                                                  const StageProgram& fragment) {
    Shader::ProgramHeader vs;
    Shader::ProgramHeader fs;
    std::memcpy(&vs, vertex.code->data(), sizeof(vs));
    std::memcpy(&fs, fragment.code->data(), sizeof(fs));
    const u32 colors = fs.ps.omap.target;
    const u32 flags = u32{fs.ps.omap.depth} | (u32{fs.ps.omap.sample_mask} << 1);
    Signature signature{{vs.vtg.imap_generic_vector, colors, flags}, {{}, colors, flags}};
    for (size_t i = 0; i < signature.fragment.inputs.size(); ++i) {
        signature.fragment.inputs[i] = fs.ps.imap_generic_vector[i].raw;
    }
    return signature;
}

ProgramWarmup::Interface<16> ProgramWarmup::Locations(Interface<16> key) {
    // Each four-bit field describes the components read from one vertex attribute.
    for (auto& byte : key.inputs) {
        byte = ((byte & 0x0f) ? 0x01 : 0) | ((byte & 0xf0) ? 0x10 : 0);
    }
    return key;
}

void ProgramWarmup::Record(std::vector<Choice>& choices, const GraphicsRequest& request) {
    for (auto& choice : choices) {
        if (choice.recipe.targets == request.targets &&
            std::memcmp(&choice.recipe.state, &request.state, sizeof(request.state)) == 0) {
            if (++choice.uses > choices.front().uses) {
                std::swap(choice, choices.front());
            }
            return;
        }
    }
    // Highly variable interfaces are poor predictors. Bound the search and the
    // amount of fixed state retained for each one.
    if (choices.size() < MAX_CHOICES) {
        choices.push_back({{request.state, request.targets}, 1});
    }
}

void ProgramWarmup::Observe(const GraphicsRequest& request) {
    if (!IsPair(request.stages)) {
        return;
    }
    const auto& vertex = request.stages[STAGE_VERTEX];
    const auto& fragment = request.stages[STAGE_FRAGMENT];
    if (observed.size() >= MAX_OBSERVATIONS || !observed.emplace(vertex.hash, fragment.hash).second) {
        return;
    }
    const auto signature = Describe(vertex, fragment);
    Record(by_vertex[signature.vertex], request);
    Record(by_location[Locations(signature.vertex)], request);
    Record(by_fragment[signature.fragment], request);
}

std::optional<ProgramWarmup::Recipe> ProgramWarmup::Find(const Signature& signature) const {
    const auto lookup = [](const auto& profiles, const auto& key) -> const Recipe* {
        const auto it = profiles.find(key);
        return it != profiles.end() ? &it->second.front().recipe : nullptr;
    };
    const auto* vertex = lookup(by_vertex, signature.vertex);
    if (!vertex) {
        vertex = lookup(by_location, Locations(signature.vertex));
    }
    const auto* fragment = lookup(by_fragment, signature.fragment);
    if (!fragment) {
        return vertex ? std::optional{*vertex} : std::nullopt;
    }
    if (!vertex || vertex->targets == fragment->targets) {
        return vertex ? *vertex : *fragment;
    }
    // The same mesh can be shaded into different targets. Interpolation and
    // outputs indicate the pass, while vertex inputs determine attribute types.
    Recipe recipe = *fragment;
    recipe.state.attributes = vertex->state.attributes;
    recipe.state.stream_stride = vertex->state.stream_stride;
    recipe.state.stream_divisor = vertex->state.stream_divisor;
    recipe.state.vertex_types = vertex->state.vertex_types;
    return recipe;
}

void ProgramWarmup::Enqueue(const Stages& stages, const std::shared_ptr<const void>& owner) {
    if (!owner || !IsPair(stages)) {
        return;
    }
    const auto& vertex = stages[STAGE_VERTEX];
    const auto& fragment = stages[STAGE_FRAGMENT];
    const Program program{vertex.hash, fragment.hash};
    if (observed.contains(program) || attempted.contains(program) ||
        attempted.size() >= MAX_ATTEMPTS) {
        return;
    }
    // Retain no program bytes. A program freed before its turn costs no translation.
    if (pending.size() == MAX_CANDIDATES) {
        pending.pop_front();
    }
    pending.push_back({vertex, fragment, owner});
}

std::optional<ProgramWarmup::Work> ProgramWarmup::Next() {
    // Keep the shared lock short even if a whole level has just been unloaded.
    for (size_t i = 0; i < SCAN_LIMIT && !pending.empty(); ++i) {
        auto candidate = std::move(pending.back());
        pending.pop_back();
        auto owner = candidate.owner.lock();
        if (!owner) {
            continue;
        }
        const auto& vertex = candidate.vertex;
        const auto& fragment = candidate.fragment;
        const Program program{vertex.hash, fragment.hash};
        if (observed.contains(program) || attempted.contains(program)) {
            continue;
        }
        if (const auto recipe = Find(Describe(vertex, fragment))) {
            attempted.insert(program);
            if (attempted.size() == MAX_ATTEMPTS) {
                pending.clear();
            }
            return Work{vertex, fragment, std::move(owner), *recipe};
        }
    }
    return {};
}

} // namespace Vulkan::Nvn::Detail
