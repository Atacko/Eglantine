// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

// VK_EXT_graphics_pipeline_library path of the NVN pipeline cache (nvn_pipeline_library setting,
// PipelineCacheOptions::graphics_pipeline_library).
//
// A draw whose pipeline is not cached gets one built in these steps (on an async worker when
// asynchronous shaders are on and the draw may be skipped: it waits for it like a default-path
// draw; on the replay thread otherwise):
//   1. translated stages: reused from an earlier pipeline with the same programs and the same
//      TranslationState (what the translation reads of the state) whose texture answers still
//      hold (ShaderSet), else translated now (one translation per key at a time, TranslationHold);
//   2. the four library parts (GraphicsPipelineLibraryCache): vertex input and fragment output
//      parts per state, pre-rasterization and fragment shader parts per module and layout (with the
//      DynamicFixedState states dynamic they do not depend on cull, depth or stencil state);
//      parts not compiled yet are compiled side by side on `part_workers`; they are the cost of a
//      "fast link" (a shader part is a full shader compile), the link itself is cheap;
//   3. a fast link of the parts (no link-time optimization);
//   4. the same pipeline compiled whole on the background `optimize_workers`, published in
//      GraphicsPipeline::optimized_handle: draws recorded from then on bind it.
// Programs are lowered when the game creates them (PrepareProgram), not at their first draw.
//
// The disk format is common to both paths. A cold preload with deferred optimization links the
// cached stages directly. A warm driver cache can return the whole pipelines cheaply, so in that
// case we also warm parts of the most recent shader sets in the background.

#include <bit>
#include <chrono>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>

#include <boost/container/small_vector.hpp>

#include <fmt/format.h>

#include "common/game_presets.h"
#include "common/logging.h"
#include "common/scope_exit.h"
#include "video_core/renderer_vulkan/nvn/nvn_debug.h"
#include "video_core/renderer_vulkan/nvn/nvn_pipeline_impl.h"

namespace Vulkan::Nvn {

namespace {
bool AllowLiveGplOptimization(u64 title_id, const Device& device) {
    if (title_id != Settings::MarioKartWorldProgramId || !device.IsNvidia()) {
        return true;
    }
    static const bool enabled = [] {
        const char* value = std::getenv("EDEN_NX2_NVN_GPL_OPTIMIZE");
        if (value && std::string_view{value} == "1") {
            return true;
        }
        LOG_INFO(Render_Vulkan, "[nvn] Mario Kart World: keeping fast-linked graphics pipelines "
                                "during play to avoid competing whole-pipeline builds");
        return false;
    }();
    return enabled;
}
} // namespace

bool PipelineCache::Impl::ShaderSet::QueriesMatch(const TextureOracle& oracle) const {
    for (const StageArtifact& stage : translated.stages) {
        if (!stage.record) {
            continue;
        }
        for (const TextureQuery& query : stage.record->queries) {
            if (!query.Matches(oracle.Query(query.stage, query.record))) {
                return false;
            }
        }
    }
    return true;
}

std::shared_ptr<PipelineCache::Impl::ShaderSet> PipelineCache::Impl::FindShaderSet(
    const TranslationKey& key, const TextureOracle& oracle) {
    std::scoped_lock lock{translation_mutex};
    const auto it = translations.find(key);
    if (it == translations.end()) {
        return nullptr;
    }
    for (const std::shared_ptr<ShaderSet>& set : it->second) {
        if (set->QueriesMatch(oracle)) {
            return set;
        }
    }
    return nullptr;
}

std::shared_ptr<PipelineCache::Impl::ShaderSet> PipelineCache::Impl::AddShaderSet(
    const TranslationKey& key, TranslateOutput translated) {
    auto set = std::make_shared<ShaderSet>();
    set->translated = std::move(translated);
    std::scoped_lock lock{translation_mutex};
    translations[key].push_back(set);
    return set;
}

PipelineCache::Impl::TranslationHold::TranslationHold(Impl& impl_, const TranslationKey& key_)
    : impl{impl_}, key{key_} {
    {
        std::scoped_lock registry{impl.translation_mutex};
        auto& slot = impl.translation_flights[key];
        if (!slot) {
            slot = std::make_shared<TranslationFlight>();
        }
        flight = slot;
        ++flight->users;
    }
    lock = std::unique_lock{flight->mutex};
}

PipelineCache::Impl::TranslationHold::~TranslationHold() {
    lock.unlock();
    std::scoped_lock registry{impl.translation_mutex};
    if (--flight->users == 0) {
        impl.translation_flights.erase(key);
    }
}

void PipelineCache::Impl::CreateShaderSetObjects(
    ShaderSet& set, const std::shared_ptr<const SharedPipelineLayout>& layout) {
    std::call_once(set.created, [&] {
        for (const StageArtifact& stage : set.translated.stages) {
            if (!stage.record) {
                continue;
            }
            const auto& words = stage.record->spirv;
            const size_t size = words.size() * sizeof(u32);
            const u64 hash = Common::CityHash64(reinterpret_cast<const char*>(words.data()), size);
            auto& shared = set.modules[stage.record->stage];
            {
                std::scoped_lock lock{translation_mutex};
                const auto [first, last] = shader_modules.equal_range(hash);
                const auto it = std::find_if(first, last, [&](const auto& item) {
                    return item.second->source->spirv == words;
                });
                if (it != last) {
                    shared = it->second;
                    ++stat_gpl_modules_reused;
                } else {
                    shared = std::make_shared<SharedModule>();
                    shared->source = stage.record;
                    shader_modules.emplace(hash, shared);
                }
            }
            // Other modules can be created in parallel. A driver failure permits a retry.
            std::call_once(shared->created, [&] {
                shared->module = device.GetLogical().CreateShaderModule({
                    .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                    .codeSize = size,
                    .pCode = words.data(),
                });
            });
        }
        set.layout = layout;
    });
}

void PipelineCache::Impl::QueueOptimize(std::shared_ptr<GraphicsPipeline> pipeline,
                                        std::shared_ptr<ShaderSet> set,
                                        const GraphicsFixedState& state,
                                        const RenderPassKey& targets) {
    if (!optimize_workers || !AllowLiveGplOptimization(options.title_id, device)) {
        return;
    }
    {
        std::scoped_lock lock{gpl_mutex};
        ++gpl_outstanding;
    }
    optimize_workers->QueueWork([this, pipeline = std::move(pipeline), set = std::move(set),
                                 state, targets] {
        {
            std::unique_lock lock{async_mutex};
            async_cv.wait(lock, [this] { return async_outstanding == 0 || stopping.load(); });
        }
        if (!stopping.load()) {
            const auto start = std::chrono::steady_clock::now();
            try {
                boost::container::small_vector<VkPipelineShaderStageCreateInfo,
                                               GRAPHICS_STAGE_COUNT>
                    stage_infos;
                bool has_tessellation = false;
                for (const u32 stage : PIPELINE_ORDER) {
                    if (!set->translated.stages[stage].record) {
                        continue;
                    }
                    has_tessellation |= stage == STAGE_TESS_CONTROL || stage == STAGE_TESS_EVAL;
                    stage_infos.push_back({
                        .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                        .pNext = nullptr,
                        .flags = 0,
                        .stage = VkStageOf(stage),
                        .module = *set->modules[stage]->module,
                        .pName = "main",
                        .pSpecializationInfo = nullptr,
                    });
                }
                // The state issues were noted when the fast-linked pipeline was described.
                std::vector<std::string> issues;
                GraphicsPipelineDescription description;
                DescribeGraphicsPipeline(
                    device,
                    GraphicsPipelineParams{
                        .state = &state,
                        .targets = &targets,
                        .render_pass = pipeline->render_pass,
                        .layout = pipeline->layout,
                        .stages = stage_infos,
                        .viewport_count = pipeline->viewport_count,
                        .attributes_read = pipeline->attributes_read,
                        .color_outputs_written = pipeline->color_outputs_written,
                        .has_tessellation = has_tessellation,
                        .mesh = pipeline->mesh,
                        .vertex_input = vertex_input_mode,
                        .dynamic_fixed = pipeline->dynamic_fixed,
                        .dynamic_blend = pipeline->dynamic_blend,
                        .dynamic_alpha_to_coverage = pipeline->dynamic_alpha_to_coverage,
                    },
                    description, issues);
                pipeline->optimized =
                    device.GetLogical().CreateGraphicsPipeline(description.ci, *vk_cache);
                // Draws recorded from now on bind the whole compile (GraphicsPipeline::Handle).
                pipeline->optimized_handle.store(*pipeline->optimized,
                                                 std::memory_order_release);
                ++stat_gpl_optimized;
                ++new_since_vk_write;
            } catch (const std::exception& e) {
                // The fast-linked pipeline stays in use: it draws the same.
                ++stat_gpl_optimize_failed;
                NoteIssue(fmt::format("pipeline: optimized compile of a fast-linked pipeline "
                                      "failed (the fast-linked one stays): {}",
                                      FirstLine(e.what())));
            }
            const u64 ns = static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                std::chrono::steady_clock::now() - start)
                                                .count());
            stat_gpl_optimize_ns += ns;
            if (ns > 50'000'000) {
                ++stat_gpl_optimize_slow;
            }
        }
        {
            std::scoped_lock lock{gpl_mutex};
            --gpl_outstanding;
        }
        gpl_cv.notify_all();
    });
}

void PipelineCache::Impl::OnPresent() {
    present_counter.fetch_add(1, std::memory_order_relaxed);
    QueueProgramWarmup();
}

void PipelineCache::Impl::ObserveProgram(const GraphicsRequest& request) {
    if (GplEnabled() && options.prefetch_graphics) {
        std::scoped_lock lock{gpl_mutex};
        program_warmup.Observe(request);
    }
}

void PipelineCache::Impl::QueueProgramWarmup() {
    // At most one speculative job on the existing background worker. Do not
    // compete with the preload or add to a burst of live compilations.
    if (!optimize_workers || !options.prefetch_graphics || !loader_done.load() ||
        live_recipe_compiles.load() || stopping.load()) {
        return;
    }
    {
        std::scoped_lock lock{gpl_mutex};
        if (warming_program || !program_warmup.Ready()) {
            return;
        }
        warming_program = true;
        ++gpl_outstanding;
    }
    const auto done = [this] {
        {
            std::scoped_lock lock{gpl_mutex};
            warming_program = false;
            --gpl_outstanding;
        }
        gpl_cv.notify_all();
    };
    try {
        optimize_workers->QueueWork([this, done] {
            SCOPE_EXIT { done(); };
            if (stopping.load() || live_recipe_compiles.load() ||
                ShaderLog::Enabled() || !Debug::Get().dump_spirv.empty()) {
                return;
            }
            try {
                std::optional<ProgramWarmup::Work> work;
                {
                    std::scoped_lock lock{gpl_mutex};
                    work = program_warmup.Next();
                }
                if (work) {
                    WarmProgram(*work);
                }
            } catch (const std::exception& e) {
                LOG_DEBUG(Render_Vulkan, "[nvn] skipped program warmup: {}", e.what());
            }
        });
    } catch (...) {
        done();
        throw;
    }
}

void PipelineCache::Impl::WarmProgram(const ProgramWarmup::Work& work) {
    const auto& [state, targets] = work.recipe;
    const auto translation =
        MakeTranslationState(state, targets, vertex_input_mode, must_emulate_scaled_formats);
    TranslateInput input;
    input.purpose = TranslateInput::Purpose::ProgramHint;
    input.oracle = &DEFAULT_ORACLE;
    input.translation = &translation;
    input.programs[STAGE_VERTEX] = &work.vertex;
    input.programs[STAGE_FRAGMENT] = &work.fragment;

    // No guest memory access. A real draw can reuse a stage only after it checks
    // the runtime state and all texture queries. Never publish a shader set,
    // executable, discovery record or failure for a guess.
    auto set = std::make_shared<ShaderSet>();
    if (!Translate(input, set->translated) || stopping.load()) {
        return;
    }
    std::array<const StageArtifact*, GRAPHICS_STAGE_COUNT> stages{};
    stages[STAGE_VERTEX] = &set->translated.stages[STAGE_VERTEX];
    stages[STAGE_FRAGMENT] = &set->translated.stages[STAGE_FRAGMENT];
    AssembleGraphics(state, targets, stages, set, Assembly::WarmParts);
}

void PipelineCache::Impl::DeferOptimize(std::shared_ptr<GraphicsPipeline> pipeline,
                                        std::shared_ptr<ShaderSet> set,
                                        const GraphicsFixedState& state,
                                        const RenderPassKey& targets) {
    if (!optimize_workers || !pipeline || !AllowLiveGplOptimization(options.title_id, device)) {
        return;
    }
    std::scoped_lock lock{gpl_mutex};
    if (stopping.load()) {
        return;
    }
    pipeline->optimize_last_present.store(0, std::memory_order_relaxed);
    pipeline->optimize_present_count = 0;
    GraphicsPipeline* const key = pipeline.get();
    deferred_optimizes.emplace(
        key, DeferredOptimize{std::move(pipeline), std::move(set), state, targets});
    key->optimize_deferred.store(true, std::memory_order_release);
}

void PipelineCache::Impl::NoteGraphicsUsed(GraphicsPipeline& pipeline) {
    if (!pipeline.optimize_deferred.load(std::memory_order_acquire)) {
        return;
    }
    const u64 cur = present_counter.load(std::memory_order_relaxed);
    if (pipeline.optimize_last_present.load(std::memory_order_relaxed) == cur) {
        return;
    }
    std::optional<DeferredOptimize> ready;
    {
        std::scoped_lock lock{gpl_mutex};
        if (!pipeline.optimize_deferred.load(std::memory_order_relaxed) ||
            pipeline.optimize_last_present.load(std::memory_order_relaxed) == cur) {
            return;
        }
        pipeline.optimize_last_present.store(cur, std::memory_order_relaxed);
        if (++pipeline.optimize_present_count < options.gpl_optimize_after_presents) {
            return;
        }
        pipeline.optimize_deferred.store(false, std::memory_order_release);
        if (const auto it = deferred_optimizes.find(&pipeline); it != deferred_optimizes.end()) {
            ready = std::move(it->second);
            deferred_optimizes.erase(it);
        }
    }
    if (ready && !stopping.load()) {
        QueueOptimize(std::move(ready->pipeline), std::move(ready->set), ready->state,
                      ready->targets);
    }
}

void PipelineCache::Impl::PrepareProgram(const std::array<StageProgram, STAGE_COUNT>& stages,
                                         std::shared_ptr<const void> owner) {
    if (!prepare_workers || !owner || stopping.load(std::memory_order_relaxed)) {
        return;
    }
    if (GplEnabled() && options.prefetch_graphics) {
        std::scoped_lock lock{gpl_mutex};
        program_warmup.Enqueue(stages, owner);
    }
    // Large startup bursts can contain thousands of programs, including variants
    // of the same stages. Keep only a short queue and leave excess work to demand.
    constexpr size_t MAX_STAGES = 128;
    constexpr size_t MAX_BYTES = 8U << 20;
    size_t bytes = 0;
    for (const auto& stage : stages) {
        if (stage.code && stage.control) {
            bytes += stage.code->size() + stage.control->size();
        }
    }
    u32 mask = 0;
    {
        std::scoped_lock lock{lowered_mutex};
        if (preparation_stages >= MAX_STAGES || bytes > MAX_BYTES - preparation_bytes) {
            return;
        }
        for (u32 i = 0; i < stages.size(); ++i) {
            const auto& stage = stages[i];
            if (stage.hash && stage.code && stage.control && !lowered.contains(stage.hash)) {
                lowered.emplace(stage.hash, std::make_shared<Lowering>());
                mask |= 1U << i;
                if (preparation_stages + std::popcount(mask) == MAX_STAGES) {
                    break;
                }
            }
        }
        if (!mask) {
            return;
        }
        preparation_stages += std::popcount(mask);
        preparation_bytes += bytes;
    }
    {
        std::scoped_lock lock{gpl_mutex};
        ++gpl_outstanding;
    }
    const auto done = [this, mask, bytes] {
        {
            std::scoped_lock lock{lowered_mutex};
            preparation_stages -= std::popcount(mask);
            preparation_bytes -= bytes;
        }
        {
            std::scoped_lock lock{gpl_mutex};
            --gpl_outstanding;
        }
        gpl_cv.notify_all();
    };
    try {
        prepare_workers->QueueWork([this, stages, mask, done, owner = std::move(owner)] {
            SCOPE_EXIT { done(); };
            try {
                for (u32 i = 0; i < stages.size() && !stopping.load(); ++i) {
                    if (mask & (1U << i)) {
                        (void)GetLowered(stages[i], i, true);
                    }
                }
            } catch (const std::exception& e) {
                LOG_WARNING(Render_Vulkan, "[nvn] background shader preparation failed: {}", e.what());
            }
        });
    } catch (...) {
        done();
        throw;
    }
}

std::shared_ptr<PipelineCache::Impl::ShaderSet> PipelineCache::Impl::FindShaderSetOf(
    const TranslationKey& key, const std::array<StageArtifact, GRAPHICS_STAGE_COUNT>& stages) {
    std::scoped_lock lock{translation_mutex};
    const auto it = translations.find(key);
    if (it == translations.end()) {
        return nullptr;
    }
    for (const std::shared_ptr<ShaderSet>& set : it->second) {
        bool same = true;
        for (u32 stage = 0; stage < GRAPHICS_STAGE_COUNT && same; ++stage) {
            const auto& have = set->translated.stages[stage].record;
            const auto& want = stages[stage].record;
            same = static_cast<bool>(have) == static_cast<bool>(want) &&
                   (!have || have->id == want->id);
        }
        if (same) {
            return set;
        }
    }
    return nullptr;
}

std::shared_ptr<PipelineCache::Impl::ShaderSet> PipelineCache::Impl::SavedShaderSet(
    const TranslationKey& key, const std::array<StageArtifact, GRAPHICS_STAGE_COUNT>& artifacts) {
    const TranslationHold hold{*this, key};
    if (auto set = FindShaderSetOf(key, artifacts)) {
        return set;
    }
    TranslateOutput translated;
    translated.stages = artifacts;
    return AddShaderSet(key, std::move(translated));
}

void PipelineCache::Impl::WarmShaderParts(
    const Disk::GraphicsPipelineRecord& record,
    const std::array<StageArtifact, GRAPHICS_STAGE_COUNT>& artifacts, const TranslationKey& key) {
    const auto set = SavedShaderSet(key, artifacts);
    std::array<const StageArtifact*, GRAPHICS_STAGE_COUNT> stages{};
    for (u32 stage = 0; stage < GRAPHICS_STAGE_COUNT; ++stage) {
        if (set->translated.stages[stage].record) {
            stages[stage] = &set->translated.stages[stage];
        }
    }
    AssembleGraphics(record.state, record.targets, stages, set, Assembly::WarmParts);
}

void PipelineCache::Impl::QueueWarmShaderParts(
    const std::vector<Disk::GraphicsPipelineRecord>& records,
    const std::unordered_map<Disk::ContentId, StageArtifact, Disk::ContentIdHash>& shaders) {
    // Compiling shader parts is the whole cost of a "fast link" (a shader part is a full shader
    // compile). The newest sets, one record each, in a few background jobs so the game keeps its
    // CPU: at most WARM_JOBS threads work on it at a time.
    constexpr size_t WARM_JOBS = 4;
    struct Item {
        Disk::GraphicsPipelineRecord record;
        std::array<StageArtifact, GRAPHICS_STAGE_COUNT> artifacts;
        TranslationKey key;
    };
    std::array<std::vector<Item>, WARM_JOBS> jobs;
    std::unordered_set<std::string> seen;
    size_t count = 0;
    for (auto it = records.rbegin(); it != records.rend() && count < MAX_WARMED_SHADER_SETS;
         ++it) {
        Item item;
        bool complete = true;
        std::string identity;
        for (u32 stage = 0; stage < GRAPHICS_STAGE_COUNT; ++stage) {
            if (it->shaders[stage].IsZero()) {
                continue;
            }
            const auto found = shaders.find(it->shaders[stage]);
            if (found == shaders.end() || found->second.record->stage != stage) {
                complete = false; // PreloadGraphics noted it
                break;
            }
            item.artifacts[stage] = found->second;
            item.key.hashes[stage] = found->second.record->program_hash;
            identity.append(reinterpret_cast<const char*>(&it->shaders[stage]),
                            sizeof(it->shaders[stage]));
        }
        if (!complete) {
            continue;
        }
        item.record = *it;
        item.key.state = MakeTranslationState(it->state, it->targets, vertex_input_mode,
                                              must_emulate_scaled_formats);
        item.key.try_switch_hash = TrySwitchesHash();
        item.key.Finalize();
        identity.append(reinterpret_cast<const char*>(&item.key.hash), sizeof(item.key.hash));
        if (!seen.insert(std::move(identity)).second) {
            continue; // another record of the same shader set: its shader parts are the same
        }
        jobs[count % WARM_JOBS].push_back(std::move(item));
        ++count;
    }
    for (std::vector<Item>& items : jobs) {
        if (items.empty()) {
            continue;
        }
        {
            std::scoped_lock lock{gpl_mutex};
            ++gpl_outstanding;
        }
        workers->QueueWork([this, items = std::move(items)] {
            for (const Item& item : items) {
                if (stopping.load()) {
                    break;
                }
                try {
                    WarmShaderParts(item.record, item.artifacts, item.key);
                } catch (const std::exception& e) {
                    NoteIssue(fmt::format("pipeline: warming shader parts failed: {}",
                                          FirstLine(e.what())));
                }
            }
            {
                std::scoped_lock lock{gpl_mutex};
                --gpl_outstanding;
            }
            gpl_cv.notify_all();
        });
    }
}

} // namespace Vulkan::Nvn
