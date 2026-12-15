// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cstring>
#include <functional>
#include <string>
#include <unordered_set>
#include <fmt/ranges.h>
#include <array>
#include <vector>

#include "common/assert.h"
#include "common/cityhash.h"
#include "common/settings.h"
#include "shader_recompiler/frontend/maxwell/control_flow.h"
#include "shader_recompiler/exception.h"
#include "shader_recompiler/object_pool.h"
#include "video_core/control/channel_state.h"
#include "video_core/dirty_flags.h"
#include "video_core/engines/kepler_compute.h"
#include "video_core/engines/maxwell_3d.h"
#include "video_core/host1x/gpu_device_memory_manager.h"
#include "video_core/memory_manager.h"
#include "video_core/nx2.h"
#include "video_core/nx2_debug_control.h"
#include "video_core/nx2_perf.h"
#include "video_core/shader_cache.h"
#include "video_core/shader_environment.h"
#include "video_core/texture_cache/util.h"

namespace VideoCommon {

void ShaderCache::InvalidateRegion(VAddr addr, size_t size) {
    std::scoped_lock lock{invalidation_mutex};
    InvalidatePagesInRegion(addr, size);
    RemovePendingShaders();
}

void ShaderCache::InvalidateRegions(std::span<const std::pair<DAddr, size_t>> sequences) {
    if (sequences.empty()) {
        return;
    }
    std::scoped_lock lock{invalidation_mutex};
    for (const auto& [addr, size] : sequences) {
        InvalidatePagesInRegion(addr, size);
    }
    RemovePendingShaders();
}

void ShaderCache::OnCacheInvalidation(VAddr addr, size_t size) {
    std::scoped_lock lock{invalidation_mutex};
    InvalidatePagesInRegion(addr, size);
}

void ShaderCache::SyncGuestHost() {
    std::scoped_lock lock{invalidation_mutex};
    RemovePendingShaders();
}

std::vector<u64> ShaderCache::RefreshDebugRejections(bool unrejected) {
    std::vector<std::pair<VAddr, VAddr>> ranges;
    std::vector<u64> dropped;
    {
        std::scoped_lock lock{lookup_mutex};
        for (const auto& [addr, entry] : lookup_cache) {
            const auto& info = entry->data;
            if (info->lowered_native &&
                (VideoCore::Nx2Debug::IsRejected(info->unique_hash) ||
                 VideoCore::Nx2Debug::IsRejected(info->lowered_native->native_program_key))) {
                ranges.emplace_back(entry->addr_start, entry->addr_end);
                dropped.push_back(info->unique_hash);
            }
        }
    }
    {
        std::scoped_lock lock{invalidation_mutex};
        for (const auto& [start, end] : ranges) {
            InvalidatePagesInRegion(start, end - start);
        }
        RemovePendingShaders();
    }
    if (unrejected) {
        std::scoped_lock lock{rejected_mutex};
        rejected_native.clear();
    }
    // shader_infos may point at removed programs: every channel must refresh its stages.
    for (const size_t id : active_channel_ids) {
        channel_storage[id].maxwell3d.dirty.flags[VideoCommon::Dirty::Shaders] = true;
    }
    LOG_INFO(HW_GPU, "Debug server rejections applied: {} cached programs dropped{}", ranges.size(),
             unrejected ? ", earlier rejections forgotten" : "");
    return dropped;
}

std::array<u64, 6> ShaderCache::GraphicsNativeKeys(
    const std::array<u64, NUM_PROGRAMS>& unique_hashes) const {
    std::array<u64, NUM_PROGRAMS> keys{};
    for (size_t index = 0; index < NUM_PROGRAMS; ++index) {
        const auto& info = shader_infos[index];
        if (unique_hashes[index] != 0 && info && info->lowered_native) {
            keys[index] = info->lowered_native->native_program_key;
        }
    }
    return keys;
}

u64 ShaderCache::ComputeNativeKey() {
    const GPUVAddr program_base{kepler_compute->regs.code_loc.Address()};
    const GPUVAddr shader_addr{program_base + kepler_compute->launch_description.program_start};
    const std::optional<VAddr> cpu_shader_addr{gpu_memory->GpuToCpuAddress(shader_addr)};
    const auto info = cpu_shader_addr ? TryGet(*cpu_shader_addr) : nullptr;
    return info && info->lowered_native ? info->lowered_native->native_program_key : 0;
}

ShaderCache::ShaderCache(Tegra::MaxwellDeviceMemoryManager& device_memory_)
    : device_memory{device_memory_} {}

// Task and mesh programs are translated with the mesh registers and the header of the pass-through
// geometry program (per-primitive outputs), so pipelines are keyed by them too.
u64 ShaderCache::MeshStateHash() const {
    using Regs = Tegra::Engines::Maxwell3D::Regs;
    const auto& regs{maxwell3d->regs};
    std::array<u32, 3 + 20> state{regs.reg_array[Regs::MeshShaderA], regs.reg_array[Regs::MeshShaderB],
                                  regs.reg_array[Regs::MeshInitShader]};
    if (regs.IsShaderConfigEnabled(Regs::ShaderType::Geometry)) {
        const auto& geometry{regs.pipelines[static_cast<size_t>(Regs::ShaderType::Geometry)]};
        const GPUVAddr address{(static_cast<u64>(geometry.reserved[0] & 0xff) << 32) |
                               geometry.reserved[1]};
        gpu_memory->ReadBlockUnsafe(address, state.data() + 3, 20 * sizeof(u32));
    }
    return Common::CityHash64(reinterpret_cast<const char*>(state.data()), sizeof(state)) | 1;
}

bool ShaderCache::RefreshStages(std::array<u64, 6>& unique_hashes) try {
    auto& dirty{maxwell3d->dirty.flags};
    const u64 inv_serial = InvalidationSerial();
    if (!dirty[VideoCommon::Dirty::Shaders] && graphics_stage_serial == inv_serial) {
        return last_shaders_valid;
    }
    dirty[VideoCommon::Dirty::Shaders] = false;
    graphics_stage_serial = inv_serial;

    const GPUVAddr base_addr{maxwell3d->regs.program_region.Address()};
    const bool native = maxwell3d->GetNativeMacroEngine().native_turing;
    const bool mesh{native && maxwell3d->regs.IsMeshEnabled()};
    const size_t memory_id = gpu_memory->GetID();
    const u64 map_serial = gpu_memory->GetMapSerial();
    // Read before anything is resolved: a program dropped meanwhile moved it on.
    const u64 code_epoch = Tegra::g_nx2_code_epoch.load(std::memory_order_acquire);
    nx2_resolved_epoch = 0;
    nx2_code_ranges = {};
    bool code_ranges_known = true;
    for (size_t index = 0; index < Tegra::Engines::Maxwell3D::Regs::MaxShaderProgram; ++index) {
        if (!maxwell3d->regs.IsShaderConfigEnabled(index)) {
            shader_infos[index].reset();
            unique_hashes[index] = 0;
            continue;
        }
        const auto& shader_config{maxwell3d->regs.pipelines[index]};
        const auto program{static_cast<Tegra::Engines::Maxwell3D::Regs::ShaderType>(index)};
        if (program == Tegra::Engines::Maxwell3D::Regs::ShaderType::Pixel &&
            !maxwell3d->regs.rasterize_enable) {
            shader_infos[index].reset();
            unique_hashes[index] = 0;
            continue;
        }
        if (mesh && program == Tegra::Engines::Maxwell3D::Regs::ShaderType::Geometry) {
            // A header without code: the mesh program's environment reads its output map.
            shader_infos[index].reset();
            unique_hashes[index] = 0;
            continue;
        }
        const GPUVAddr shader_addr{native
            ? (static_cast<u64>(shader_config.reserved[0] & 0xff) << 32) | shader_config.reserved[1]
            : base_addr + shader_config.offset};
        std::optional<VAddr> cpu_shader_addr;
        auto shader_info =
            TryGetResolved(shader_addr, memory_id, map_serial, inv_serial, cpu_shader_addr);
        if (!shader_info && !cpu_shader_addr) {
            LOG_ERROR(HW_GPU, "Invalid GPU address for shader {:#016x}", shader_addr);
            last_shaders_valid = false;
            return false;
        }
        if (!shader_info && native && IsRejected(*cpu_shader_addr)) {
            // A rejected program fails the same way every time it is bound: skip its draws
            // without rethrowing (two C++ throws each time cost ~1-2% of the GPU thread).
            maxwell3d->GetNativeMacroEngine().native_execution_failed = true;
            last_shaders_valid = false;
            return false;
        }
        if (!shader_info) {
            const u32 start_address{native ? 0 : shader_config.offset};
            const GPUVAddr program_address{native ? shader_addr : base_addr};
            const bool legacy{LegacyVertexLowering(unique_hashes[index])};
            try {
                // Native programs are lowered while the environment is built (once: the
                // ShaderInfo keeps the result for the pipeline's environments).
                RethrowIfRejected(*cpu_shader_addr);
                GraphicsEnvironment env{*maxwell3d, *gpu_memory, program, program_address,
                                        start_address, {}, legacy};
                shader_info = MakeShaderInfo(env, *cpu_shader_addr);
                CacheResolved(shader_addr, memory_id, map_serial, inv_serial, shader_info);
            } catch (const Shader::Exception&) {
                const bool vertex{
                    program == Tegra::Engines::Maxwell3D::Regs::ShaderType::VertexB};
                if (native && vertex && !legacy &&
                    RequestLegacyVertexLowering(unique_hashes[index])) {
                    // The direct Ampere frontend rejected this vertex program: retry it through
                    // the Maxwell lowering instead of remembering the rejection.
                    LOG_WARNING(HW_GPU,
                                "Native vertex shader {:016x} rejected, retrying with Maxwell "
                                "lowering",
                                unique_hashes[index]);
                    try {
                        GraphicsEnvironment env{*maxwell3d, *gpu_memory, program,
                                                program_address, start_address, {}, true};
                        shader_info = MakeShaderInfo(env, *cpu_shader_addr);
                        CacheResolved(shader_addr, memory_id, map_serial, inv_serial, shader_info);
                    } catch (const Shader::Exception&) {
                        RememberRejection(*cpu_shader_addr);
                        throw;
                    }
                } else {
                    RememberRejection(*cpu_shader_addr);
                    // Once per program: which stage slot it is bound to, its header and the slot's
                    // registers (to tell how a pipeline with task/mesh programs is set up).
                    static std::unordered_set<GPUVAddr> described;
                    if (native && described.insert(shader_addr).second) {
                        std::array<u32, 5> header{};
                        gpu_memory->ReadBlockUnsafe(shader_addr, header.data(), sizeof(header));
                        std::array<u32, sizeof(shader_config) / sizeof(u32)> config{};
                        std::memcpy(config.data(), &shader_config, sizeof(config));
                        LOG_ERROR(HW_GPU, "Rejected program {:#x} is bound to stage {}: header {:08x}, slot {:08x}",
                                  shader_addr, index, fmt::join(header, " "), fmt::join(config, " "));
                    }
                    throw;
                }
            }
        }
        unique_hashes[index] = shader_info->unique_hash;
        if (mesh && (program == Tegra::Engines::Maxwell3D::Regs::ShaderType::VertexB ||
                     program == Tegra::Engines::Maxwell3D::Regs::ShaderType::Tessellation)) {
            const u64 mesh_state{MeshStateHash()};
            unique_hashes[index] ^= mesh_state;
            if (seen_mesh_states.size() < 64 &&
                std::ranges::find(seen_mesh_states, mesh_state) == seen_mesh_states.end()) {
                seen_mesh_states.push_back(mesh_state);
            }
        }
        if (VideoCommon::Nx2Perf::On(VideoCommon::Nx2Perf::Opt::MacroReadWriterSet)) {
            const std::optional<DAddr> code{cpu_shader_addr ? cpu_shader_addr
                                                            : gpu_memory->GpuToCpuAddress(shader_addr)};
            // No range: nothing can be proven for these programs (nx2_resolved_epoch stays 0).
            code_ranges_known &= code.has_value();
            nx2_code_ranges[index] = {code ? *code : 0,
                                      code ? (std::max<u64>)(shader_info->size_bytes, 1) : 0};
        }
        shader_infos[index] = std::move(shader_info);
    }
    last_shaders_valid = true;
    if (VideoCommon::Nx2Perf::On(VideoCommon::Nx2Perf::Opt::MacroReadWriterSet) &&
        code_ranges_known) {
        nx2_resolved_epoch = code_epoch;
        nx2_resolved_map = map_serial;
    }
    return true;
} catch (const Shader::Exception& error) {
    auto& native = maxwell3d->GetNativeMacroEngine();
    if (!native.native_turing) throw;
    native.native_execution_failed = true;
    last_shaders_valid = false;
    // Each rejected program is logged once (the draws that use it keep failing quietly).
    static std::unordered_set<std::string> logged;
    if (logged.insert(error.what()).second) {
        LOG_ERROR(HW_GPU, "Native graphics shader rejected: {}", error.what());
    }
    // Once: show what the vertex stage has bound, to find where an unbound bank's data lives.
    static std::vector<std::string> dumped_errors;
    if (const std::string what{error.what()};
        what.find("constant buffer") != std::string::npos && dumped_errors.size() < 12 &&
        std::count(dumped_errors.begin(), dumped_errors.end(), what) < 3) {
        dumped_errors.push_back(what);
        LOG_INFO(HW_GPU, "VS cbuf dump for: {}", what.substr(0, 40));
        for (u32 slot = 3; slot < 8; ++slot) {
            const auto& buffer = maxwell3d->state.shader_stages[0].const_buffers[slot];
            if (!buffer.enabled) continue;
            std::array<u32, 24> words{};
            gpu_memory->ReadBlockUnsafe(buffer.address, words.data(), sizeof(words));
            LOG_INFO(HW_GPU, "VS cbuf {} at {:#x} size {:#x}: {:08x}", slot, buffer.address, buffer.size,
                     fmt::join(words, " "));
        }
    }
    return false;
}

std::shared_ptr<const ShaderInfo> ShaderCache::ComputeShader() {
    const GPUVAddr program_base{kepler_compute->regs.code_loc.Address()};
    const auto& qmd{kepler_compute->launch_description};
    const GPUVAddr shader_addr{program_base + qmd.program_start};
    const size_t memory_id = gpu_memory->GetID();
    const u64 map_serial = gpu_memory->GetMapSerial();
    const u64 inv_serial = invalidation_serial.load(std::memory_order_acquire);
    std::optional<VAddr> cpu_shader_addr;
    if (auto shader =
            TryGetResolved(shader_addr, memory_id, map_serial, inv_serial, cpu_shader_addr)) {
        return shader;
    }
    if (!cpu_shader_addr) {
        LOG_ERROR(HW_GPU, "Invalid GPU address for shader {:#016x}", shader_addr);
        return nullptr;
    }
    RethrowIfRejected(*cpu_shader_addr);
    try {
        ComputeEnvironment env{*kepler_compute, *gpu_memory, program_base, qmd.program_start};
        auto shader = MakeShaderInfo(env, *cpu_shader_addr);
        CacheResolved(shader_addr, memory_id, map_serial, inv_serial, shader);
        return shader;
    } catch (const Shader::Exception&) {
        RememberRejection(*cpu_shader_addr);
        throw;
    }
}

void ShaderCache::RethrowIfRejected(VAddr addr) {
    std::scoped_lock lock{rejected_mutex};
    if (const auto it = rejected_native.find(addr); it != rejected_native.end()) {
        std::rethrow_exception(it->second);
    }
}

bool ShaderCache::IsRejected(VAddr addr) {
    std::scoped_lock lock{rejected_mutex};
    return rejected_native.contains(addr);
}

void ShaderCache::RememberRejection(VAddr addr) {
    std::scoped_lock lock{rejected_mutex};
    rejected_native.emplace(addr, std::current_exception());
    // InnerInvalidation skips pages the filter never saw; a rewrite here must still drop this.
    page_filter.Mark(addr, 1);
    rejected_lowest.store((std::min)(rejected_lowest.load(std::memory_order_relaxed), addr),
                          std::memory_order_relaxed);
    rejected_highest.store((std::max)(rejected_highest.load(std::memory_order_relaxed), addr),
                           std::memory_order_relaxed);
}

void ShaderCache::GetGraphicsEnvironments(GraphicsEnvironments& result,
                                          const std::array<u64, NUM_PROGRAMS>& unique_hashes) {
    size_t env_index{};
    const GPUVAddr base_addr{maxwell3d->regs.program_region.Address()};
    const bool native = maxwell3d->GetNativeMacroEngine().native_turing;
    for (size_t index = 0; index < NUM_PROGRAMS; ++index) {
        if (unique_hashes[index] == 0) {
            continue;
        }
        const auto program{static_cast<Tegra::Engines::Maxwell3D::Regs::ShaderType>(index)};
        auto& env{result.envs[index]};
        const auto& config = maxwell3d->regs.pipelines[index];
        const u32 start_address{native ? 0 : config.offset};
        const GPUVAddr address = native
            ? (static_cast<u64>(config.reserved[0] & 0xff) << 32) | config.reserved[1]
            : base_addr;
        env = GraphicsEnvironment{*maxwell3d, *gpu_memory, program, address, start_address,
                                  shader_infos[index]->lowered_native};
        env.SetCachedSize(shader_infos[index]->size_bytes);
        result.env_ptrs[env_index++] = &env;
    }
}

bool ShaderCache::LegacyVertexLowering(u64 unique_hash) const {
    if (Settings::values.force_maxwell_vertex.GetValue() ||
        std::getenv("EDEN_TEST_FORCE_LEGACY_VERTEX")) {
        return true;
    }
    std::scoped_lock lock{legacy_vertex_mutex};
    return legacy_vertex_hashes.contains(unique_hash);
}

bool ShaderCache::RequestLegacyVertexLowering(u64 unique_hash) {
    std::scoped_lock lock{legacy_vertex_mutex};
    return legacy_vertex_hashes.insert(unique_hash).second;
}

bool ShaderCache::DropShader(u64 unique_hash) {
    std::vector<std::pair<VAddr, VAddr>> ranges;
    {
        std::scoped_lock lock{lookup_mutex};
        for (const auto& [addr, entry] : lookup_cache) {
            // Only the direct code is dropped: once lowered to Maxwell, retrying it would loop.
            if (entry->data->unique_hash == unique_hash && entry->data->lowered_native &&
                !entry->data->lowered_native->native.empty()) {
                ranges.emplace_back(entry->addr_start, entry->addr_end);
            }
        }
    }
    if (ranges.empty()) {
        return false;
    }
    std::scoped_lock lock{invalidation_mutex};
    for (const auto& [start, end] : ranges) {
        InvalidatePagesInRegion(start, end - start);
    }
    RemovePendingShaders();
    return true;
}

std::shared_ptr<const ShaderInfo> ShaderCache::TryGet(VAddr addr) const {
    std::scoped_lock lock{lookup_mutex};

    const auto it = lookup_cache.find(addr);
    if (it == lookup_cache.end()) {
        return nullptr;
    }
    return it->second->data;
}

std::shared_ptr<const ShaderInfo> ShaderCache::TryGetResolved(
    GPUVAddr shader_addr, size_t memory_id, u64 map_serial, u64 inv_serial,
    std::optional<VAddr>& out_cpu_addr) {
    const size_t slot = ((shader_addr >> 4) ^ (shader_addr >> 16) ^ memory_id) &
                        (ResolvedShaderCacheSize - 1);
    auto& entry = resolved_shader_cache[slot];
    if (entry.shader_addr == shader_addr && entry.memory_id == memory_id &&
        entry.map_serial == map_serial && entry.invalidation_serial == inv_serial &&
        entry.info != nullptr) {
        return entry.info;
    }
    out_cpu_addr = gpu_memory->GpuToCpuAddress(shader_addr);
    if (!out_cpu_addr) {
        return nullptr;
    }
    const auto info = TryGet(*out_cpu_addr);
    CacheResolved(shader_addr, memory_id, map_serial, inv_serial, info);
    return info;
}

void ShaderCache::CacheResolved(GPUVAddr shader_addr, size_t memory_id, u64 map_serial,
                                u64 inv_serial, const std::shared_ptr<const ShaderInfo>& info) noexcept {
    if (!info) {
        return;
    }
    const size_t slot = ((shader_addr >> 4) ^ (shader_addr >> 16) ^ memory_id) &
                        (ResolvedShaderCacheSize - 1);
    auto& entry = resolved_shader_cache[slot];
    entry.shader_addr = shader_addr;
    entry.memory_id = memory_id;
    entry.map_serial = map_serial;
    entry.invalidation_serial = inv_serial;
    entry.info = info;
}

void ShaderCache::Register(const std::shared_ptr<const ShaderInfo>& data, VAddr addr, size_t size) {
    std::scoped_lock lock{invalidation_mutex, lookup_mutex};

    const VAddr addr_end = addr + size;
    auto [it, inserted] =
        lookup_cache.try_emplace(addr, std::make_unique<Entry>(Entry{addr, addr_end, data}));
    ASSERT(inserted);
    Entry* const entry = it->second.get();
    page_filter.Mark(addr, size);

    const u64 page_end = (addr_end + YUZU_PAGESIZE - 1) >> YUZU_PAGEBITS;
    for (u64 page = addr >> YUZU_PAGEBITS; page < page_end; ++page) {
        invalidation_cache[page].push_back(entry);
    }

    device_memory.UpdatePagesCachedCount(addr, size, 1);
}

void ShaderCache::InvalidatePagesInRegion(VAddr addr, size_t size) {
    const VAddr addr_end = addr + size;
    // Rejected programs are few and in a few places: look at them only for writes that can
    // reach them (this runs for every inline upload and pre-draw invalidation).
    if (addr_end > rejected_lowest.load(std::memory_order_relaxed) &&
        addr <= rejected_highest.load(std::memory_order_relaxed)) {
        std::scoped_lock lock{rejected_mutex};
        boost::unordered::erase_if(rejected_native, [&](const auto& rejected) {
            return rejected.first >= addr && rejected.first < addr_end;
        });
    }
    const u64 page_end = (addr_end + YUZU_PAGESIZE - 1) >> YUZU_PAGEBITS;
    for (u64 page = addr >> YUZU_PAGEBITS; page < page_end; ++page) {
        auto it = invalidation_cache.find(page);
        if (it == invalidation_cache.end()) {
            continue;
        }
        InvalidatePageEntries(it->second, addr, addr_end);
    }
}

void ShaderCache::RemovePendingShaders() {
    if (marked_for_removal.empty()) {
        return;
    }
    // Remove duplicates
    std::ranges::sort(marked_for_removal);
    marked_for_removal.erase(std::unique(marked_for_removal.begin(), marked_for_removal.end()),
                             marked_for_removal.end());
    std::scoped_lock lock{lookup_mutex};
    for (Entry* const entry : marked_for_removal) {
        auto const it = lookup_cache.find(entry->addr_start);
        ASSERT(it != lookup_cache.end());
        lookup_cache.erase(it);
    }
    marked_for_removal.clear();
    invalidation_serial.fetch_add(1, std::memory_order_release);
}

void ShaderCache::InvalidatePageEntries(std::vector<Entry*>& entries, VAddr addr, VAddr addr_end) {
    size_t index = 0;
    bool invalidated = false;
    while (index < entries.size()) {
        Entry* const entry = entries[index];
        if (!entry->Overlaps(addr, addr_end)) {
            ++index;
            continue;
        }

        UnmarkMemory(entry);
        RemoveEntryFromInvalidationCache(entry);
        marked_for_removal.push_back(entry);
        invalidated = true;
    }
    if (invalidated) {
        invalidation_serial.fetch_add(1, std::memory_order_release);
        // Every MacroReadWriterSet proof made before this may name a program that changed.
        Tegra::Nx2BumpCodeEpoch();
    }
}

void ShaderCache::RemoveEntryFromInvalidationCache(const Entry* entry) {
    const u64 page_end = (entry->addr_end + YUZU_PAGESIZE - 1) >> YUZU_PAGEBITS;
    for (u64 page = entry->addr_start >> YUZU_PAGEBITS; page < page_end; ++page) {
        const auto entries_it = invalidation_cache.find(page);
        ASSERT(entries_it != invalidation_cache.end());
        std::vector<Entry*>& entries = entries_it->second;

        const auto entry_it = std::ranges::find(entries, entry);
        ASSERT(entry_it != entries.end());
        entries.erase(entry_it);
    }
}

void ShaderCache::UnmarkMemory(Entry* entry) {
    if (!entry->is_memory_marked) {
        return;
    }
    entry->is_memory_marked = false;

    const VAddr addr = entry->addr_start;
    const size_t size = entry->addr_end - addr;
    device_memory.UpdatePagesCachedCount(addr, size, -1);
}

std::shared_ptr<const ShaderInfo> ShaderCache::MakeShaderInfo(GenericEnvironment& env,
                                                              VAddr cpu_addr) {
    auto info = std::make_shared<ShaderInfo>();
    if (const std::optional<u64> cached_hash{env.Analyze()}) {
        info->unique_hash = *cached_hash;
        info->size_bytes = env.CachedSizeBytes();
    } else {
        // Slow path, not really hit on commercial games
        // Build a control flow graph to get the real shader size
        Shader::ObjectPool<Shader::Maxwell::Flow::Block> flow_block;
        Shader::Maxwell::Flow::CFG cfg{env, flow_block, env.StartAddress()};
        info->unique_hash = env.CalculateHash();
        info->size_bytes = env.ReadSizeBytes();
    }
    info->lowered_native = env.LoweredNative();
    info->writes_fragment_depth =
        env.ShaderStage() == Shader::Stage::Fragment && env.SPH().ps.omap.depth != 0;
    const size_t size_bytes{env.SourceSizeBytes() ? env.SourceSizeBytes() : info->size_bytes};
    Register(info, cpu_addr, size_bytes);
    return info;
}

} // namespace VideoCommon
