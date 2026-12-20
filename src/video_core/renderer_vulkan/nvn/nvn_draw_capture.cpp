// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <exception>
#include <string>
#include <utility>

#include <fmt/format.h>
#include <fmt/ranges.h>

#include "video_core/renderer_vulkan/maxwell_to_vk.h"
#include "video_core/nvn/shader/nvn_program_map.h"
#include "video_core/renderer_vulkan/nvn/nvn_draw.h"
#include "video_core/surface.h"
#include "video_core/texture_cache/formatter.h"

namespace Vulkan::Nvn {

namespace {

using VideoCore::Surface::PixelFormat;

constexpr u32 DEPTH_SLOT = 8;
constexpr u32 STENCIL_SLOT = 9;
constexpr size_t MAX_PASS_SHADERS = 64;
constexpr u32 INDIRECT_WORDS = 64;

constexpr std::array<const char*, STAGE_COUNT> STAGE_NAMES{
    "vertex", "fragment", "geometry", "tess_control", "tess_eval", "compute", "task", "mesh"};

enum class BufferType : u32 {
    Uniform,
    Storage,
    DriverBank,
    HandleTable,
    ProgramConstants,
    PushConstants,
    Vertex,
    Index,
    Indirect,
    IndirectCount,
};

const char* BufferTypeName(BufferType type) {
    switch (type) {
    case BufferType::Uniform:
        return "uniform";
    case BufferType::Storage:
        return "storage";
    case BufferType::DriverBank:
        return "driver_bank";
    case BufferType::HandleTable:
        return "handle_table";
    case BufferType::ProgramConstants:
        return "program_constants";
    case BufferType::PushConstants:
        return "push_constants";
    case BufferType::Vertex:
        return "vertex";
    case BufferType::Index:
        return "index";
    case BufferType::Indirect:
        return "indirect";
    case BufferType::IndirectCount:
        return "indirect_count";
    }
    return "unknown";
}

const char* BackingSource(Pool::Backing backing) {
    switch (backing) {
    case Pool::Backing::Imported:
        return "imported";
    case Pool::Backing::Mirror:
        return "mirror";
    case Pool::Backing::DeviceLocal:
        return "device_local";
    case Pool::Backing::Virtual:
        return "virtual";
    default:
        return "unbacked";
    }
}

u64 HandleOf(VkBuffer buffer) {
    return static_cast<u64>(reinterpret_cast<uintptr_t>(buffer));
}

VkFormat UnormOf(VkFormat format) {
    switch (format) {
    case VK_FORMAT_R8G8B8A8_SRGB:
        return VK_FORMAT_R8G8B8A8_UNORM;
    case VK_FORMAT_B8G8R8A8_SRGB:
        return VK_FORMAT_B8G8R8A8_UNORM;
    case VK_FORMAT_A8B8G8R8_SRGB_PACK32:
        return VK_FORMAT_A8B8G8R8_UNORM_PACK32;
    default:
        return format;
    }
}

PixelFormat StandinBlocks(const HostFormat& host) {
    const bool srgb = VideoCore::Surface::IsPixelFormatSRGB(host.pixel_format);
    switch (BcStandinOf(host)) {
    case AstcStandin::Bc1:
        return srgb ? PixelFormat::BC1_RGBA_SRGB : PixelFormat::BC1_RGBA_UNORM;
    case AstcStandin::Bc7:
        return srgb ? PixelFormat::BC7_SRGB : PixelFormat::BC7_UNORM;
    case AstcStandin::Bc4:
        return PixelFormat::BC4_UNORM;
    case AstcStandin::Bc5:
        return PixelFormat::BC5_UNORM;
    default:
        return srgb ? PixelFormat::BC3_SRGB : PixelFormat::BC3_UNORM;
    }
}

bool SameTargets(const std::vector<DrawContext::CaptureTarget>& a,
                 const std::vector<DrawContext::CaptureTarget>& b) {
    return std::ranges::equal(a, b, [](const auto& x, const auto& y) {
        return x.storage == y.storage && x.level == y.level && x.layer == y.layer &&
               x.slot == y.slot && x.stencil == y.stencil;
    });
}

}

bool DrawContext::CaptureWantsSampled() const {
    const DebugCaptureFrame* const frame = impl.CollectingCapture();
    return frame != nullptr && frame->Options().sampled;
}

std::vector<DrawContext::CaptureTarget> DrawContext::CaptureCurrentTargets() const {
    std::vector<CaptureTarget> targets;
    for (u32 slot = 0; slot < color_target_count; ++slot) {
        const TargetBinding& target = color_targets[slot];
        if (target.texture && target.texture->storage) {
            targets.push_back({target.texture->storage, target.ref.texture.level,
                               target.ref.texture.layer, slot, false});
        }
    }
    if (depth_target.texture && depth_target.texture->storage) {
        const auto& storage = depth_target.texture->storage;
        targets.push_back({storage, depth_target.ref.texture.level, depth_target.ref.texture.layer,
                           DEPTH_SLOT, false});
        if (storage->host.stencil) {
            targets.push_back({storage, depth_target.ref.texture.level,
                               depth_target.ref.texture.layer, STENCIL_SLOT, true});
        }
    }
    return targets;
}

void DrawContext::CaptureOnPassBegin() {
    std::shared_ptr<DebugCaptureFrame> frame = impl.CollectingCaptureShared();
    if (!frame) {
        capture_pass.reset();
        capture_sampled.clear();
        return;
    }
    std::vector<CaptureTarget> targets = CaptureCurrentTargets();
    if (capture_pass && (capture_pass->frame != frame || !SameTargets(capture_pass->targets, targets))) {
        capture_pass.reset();
    }
    if (!capture_pass) {
        capture_pass = CapturePass{
            .frame = std::move(frame),
            .first_draw = 0,
            .targets = std::move(targets),
        };
        capture_pass->first_draw = capture_pass->frame->draws;
        capture_sampled_index = 0;
    }
}

void DrawContext::CaptureOnDraw(const PipelineBase& pipe, const IndexRange* index,
                                const BufferRef& index_ref,
                                const std::array<BufferRef, MAX_VERTEX_STREAMS>& vertex,
                                u32 used_streams) {
    capture_preparing = false;
    capture_sampled_released = capture_sampled.size();
    const CaptureCall call = std::exchange(capture_call, CaptureCall{});
    std::shared_ptr<DebugCaptureFrame> frame_owner = impl.CollectingCaptureShared();
    DebugCaptureFrame* const frame = frame_owner.get();
    if (frame == nullptr) {
        return;
    }
    std::vector<u64> hashes;
    std::vector<u64> keys;
    std::vector<std::string> names;
    for (u32 stage = 0; stage < GRAPHICS_STAGE_COUNT; ++stage) {
        const u64 serial = stages[stage].program_serial;
        if (serial == 0 || stage == STAGE_COMPUTE || !pipe.stages[stage].present) {
            continue;
        }
        const auto it = resources.program_hashes.find(serial);
        const u64 hash = it == resources.program_hashes.end() ? 0 : it->second[stage];
        if (hash == 0) {
            continue;
        }
        hashes.push_back(hash);
        keys.push_back(CaptureNativeKey(*frame, stage, hash));
        names.push_back(fmt::format("\"{}\"", STAGE_NAMES[stage]));
    }
    if (capture_pass && capture_pass->frame.get() == frame) {
        for (size_t i = 0; i < hashes.size(); ++i) {
            auto& pass_hashes = capture_pass->hashes;
            if (pass_hashes.size() < MAX_PASS_SHADERS &&
                std::ranges::find(pass_hashes, hashes[i]) == pass_hashes.end()) {
                pass_hashes.push_back(hashes[i]);
                capture_pass->keys.push_back(keys[i]);
            }
        }
    }
    const u32 draw = frame->draws++;
    const u32 pass = frame->passes;
    const std::string shaders = DebugCaptureShaderList(hashes, keys);
    const std::string stage_list = fmt::format("{}", fmt::join(names, ","));
    if (frame->FirstPipelineUse(std::bit_cast<u64>(bound_pipeline))) {
        frame->NoteRecord(fmt::format(
            R"({{"kind":"pipeline","pass":{},"draw":{},{},"stages":[{}],"handle":"{:#x}",)"
            R"("mesh":{}}})",
            pass, draw, shaders, stage_list, std::bit_cast<u64>(bound_pipeline), call.mesh));
    }
    if (!frame->Options().buffers) {
        return;
    }
    std::string attributes;
    std::string streams;
    std::string stream_info;
    if (!call.mesh) {
        for (u32 i = 0; i < MAX_VERTEX_ATTRIBUTES; ++i) {
            if (fixed.attributes[i] != 0) {
                attributes += fmt::format("{}[{},\"{:#010x}\"]", attributes.empty() ? "" : ",", i,
                                          fixed.attributes[i]);
            }
        }
        for (u32 mask = used_streams; mask != 0; mask &= mask - 1) {
            const u32 slot = static_cast<u32>(std::countr_zero(mask));
            const char* const separator = streams.empty() ? "" : ",";
            streams += fmt::format("{}[{},\"{:#010x}\"]", separator, slot,
                                   (fixed.stream_stride[slot] & 0xfff) | (1u << 12));
            stream_info += fmt::format(
                R"({}{{"slot":{},"stride":{},"divisor":{},"gpu_addr":"{:#x}","size":{}}})",
                separator, slot, fixed.stream_stride[slot], fixed.stream_divisor[slot],
                vertex_buffers[slot].address, vertex_buffers[slot].size);
        }
    }
    const bool indirect = call.indirect != 0;
    std::string args = fmt::format(
        R"({{"kind":"draw_args","pass":{},"draw":{},{},"stages":[{}],"topology":{},)"
        R"("indexed":{},"mesh":{},"vertex_first":{},"vertex_count":{},"index_first":0,)"
        R"("index_count":{},"index_format":{},"base_vertex":{},"base_instance":{},)"
        R"("instance_count":{},"attributes":[{}],"streams":[{}],"stream_info":[{}])",
        pass, draw, shaders, stage_list, call.mode, call.indexed, call.mesh,
        call.indexed ? 0 : call.first, call.indexed ? 0 : call.count,
        call.indexed ? call.count : 0, call.index_type, call.base_vertex, call.base_instance,
        call.instance_count, attributes, streams, stream_info);
    if (call.indexed) {
        args += fmt::format(
            R"(,"index":{{"gpu_addr":"{:#x}","bytes":{},"type":{},"converted":{}}})",
            call.index_address, index != nullptr ? index->bytes : 0, call.index_type,
            call.converted_indices);
    }
    if (call.mesh) {
        args += fmt::format(R"(,"mesh_dims":{},"mesh_groups":[{},{},{}],"mesh_first":{})",
                            call.mesh_dims, call.mesh_groups[0], call.mesh_groups[1],
                            call.mesh_groups[2], call.first);
    }
    if (indirect) {
        std::vector<u32> words;
        const u64 record_bytes =
            call.stride != 0 ? u64{(std::min)(call.max_draws, 4u)} * call.stride : call.args_size;
        const u64 bytes = (std::min<u64>)(record_bytes, INDIRECT_WORDS * 4) & ~u64{3};
        if (bytes != 0) {
            if (const u8* guest = impl.GuestPointer(call.indirect, bytes)) {
                words.resize(bytes / 4);
                std::memcpy(words.data(), guest, bytes);
            }
        }
        args += fmt::format(
            R"(,"indirect":"{:#x}","include_count":{},"count_addr":"{:#x}","max_draws":{},)"
            R"("stride":{},"quads_converted":{},"indirect_words_guest":[{}])",
            call.indirect, call.count_address != 0, call.count_address, call.max_draws,
            call.stride, call.quads_converted, fmt::join(words, ","));
    }
    frame->NoteRecord(args + "}");

    const std::string owner = fmt::format(R"("pass":{},"draw":{})", pass, draw);
    CaptureDescriptorBuffers(frame_owner, pipe, owner, false);
    const auto input = [&](BufferType type, s32 slot, u64 address, const BufferRef& ref,
                           u64 bound_size) {
        const bool arguments = type == BufferType::Indirect || type == BufferType::IndirectCount;
        const std::string source =
            CaptureBufferSource(ref, ref.buffer, arguments ? "arguments_copy" : "staged");
        const u64 device = ref.pool != nullptr ? ref.pool->address + ref.pool_offset : 0;
        CaptureBufferRange(
            frame_owner, ref.buffer, ref.offset, bound_size,
            {0, static_cast<u32>(type), static_cast<u32>(slot), HandleOf(ref.buffer), ref.offset,
             bound_size},
            fmt::format(R"("kind":"buffer",{},"type":"{}","slot":{},"gpu_addr":"{:#x}",)"
                        R"("device_addr":"{:#x}","bound_size":{},"source":"{}","host":"{:#x}",)"
                        R"("host_offset":{},"timing":"pass_end")",
                        owner, BufferTypeName(type), slot, address, device, bound_size, source,
                        HandleOf(ref.buffer), ref.offset));
    };
    for (u32 mask = used_streams; mask != 0; mask &= mask - 1) {
        const u32 slot = static_cast<u32>(std::countr_zero(mask));
        input(BufferType::Vertex, static_cast<s32>(slot), vertex_buffers[slot].address,
              vertex[slot], vertex_buffers[slot].size);
    }
    if (index != nullptr && index_ref.buffer != VK_NULL_HANDLE) {
        input(BufferType::Index, -1, index->address, index_ref, index->bytes);
    }
    if (indirect && call.args.buffer != VK_NULL_HANDLE) {
        input(BufferType::Indirect, -2, call.indirect, call.args, call.args_size);
    }
    if (call.count_address != 0 && call.count_ref.buffer != VK_NULL_HANDLE) {
        input(BufferType::IndirectCount, -3, call.count_address, call.count_ref, sizeof(u32));
    }
}

void DrawContext::CaptureBeforeDispatch(const PipelineBase& pipe, u64 hash,
                                        const VC::DispatchPayload& p,
                                        const VC::NvnControl& control,
                                        const BufferRef* arguments) {
    std::shared_ptr<DebugCaptureFrame> frame = impl.CollectingCaptureShared();
    if (!frame || !frame->Options().buffers) {
        return;
    }
    const u32 dispatch = frame->dispatches;
    const u32 draws = frame->draws;
    const u64 key = CaptureNativeKey(*frame, STAGE_COMPUTE, hash);
    const std::string shaders = DebugCaptureShaderList(std::array{hash}, std::array{key});
    const u32 push_words = (std::min<u32>)(control.compute.push_constant_words,
                                           static_cast<u32>(VC::PushConstantBankSize / 4));
    std::vector<u32> push(push_words);
    std::memcpy(push.data(), push_constants[1].data(), push.size() * sizeof(u32));
    std::string launch = fmt::format(
        R"({{"kind":"launch","dispatch":{},"after_draws":{},{},"grid":[{},{},{}],)"
        R"("block":[{},{},{}],"shared_memory":{},"local_memory":{},"registers":{},)"
        R"("push_constant_words":{},"push_constants":[{}])",
        dispatch, draws, shaders, p.x, p.y, p.z, control.thread_group[0],
        control.thread_group[1], control.thread_group[2], control.shared_memory_bytes,
        control.LocalMemoryBytes(), control.register_count, control.compute.push_constant_words,
        fmt::join(push, ","));
    if (p.indirect != 0) {
        launch += fmt::format(R"(,"indirect":"{:#x}")", p.indirect);
        if (const u8* guest = impl.GuestPointer(p.indirect, 3 * sizeof(u32))) {
            std::array<u32, 3> grid{};
            std::memcpy(grid.data(), guest, sizeof(grid));
            launch += fmt::format(R"(,"indirect_grid_guest":[{},{},{}])", grid[0], grid[1],
                                  grid[2]);
        }
    }
    frame->NoteRecord(launch + "}");
    const std::string owner = fmt::format(R"("dispatch":{},"after_draws":{})", dispatch, draws);
    CaptureDescriptorBuffers(frame, pipe, owner, true);
    if (arguments != nullptr && arguments->buffer != VK_NULL_HANDLE) {
        const u64 bound = 3 * sizeof(u32);
        CaptureBufferRange(
            frame, arguments->buffer, arguments->offset, bound,
            {hash, static_cast<u32>(BufferType::Indirect), ~0u, HandleOf(arguments->buffer),
             arguments->offset, bound},
            fmt::format(R"("kind":"buffer",{},{},"type":"indirect","slot":-2,"gpu_addr":"{:#x}",)"
                        R"("device_addr":"{:#x}","bound_size":{},"source":"{}","host":"{:#x}",)"
                        R"("host_offset":{},"timing":"before_dispatch")",
                        owner, shaders, p.indirect,
                        arguments->pool != nullptr
                            ? arguments->pool->address + arguments->pool_offset
                            : 0,
                        bound, CaptureBufferSource(*arguments, arguments->buffer, "arguments_copy"),
                        HandleOf(arguments->buffer), arguments->offset));
    }
    CaptureFlushBuffers();
}

void DrawContext::CaptureDescriptorBuffers(const std::shared_ptr<DebugCaptureFrame>& frame,
                                           const PipelineBase& pipe, const std::string& owner,
                                           bool immediate) {
    const VC::DescriptorLayout& layout = pipe.descriptors;
    const char* const timing = immediate ? "before_dispatch" : "pass_end";
    size_t info_index = 0;
    for (const VC::DescriptorBinding& binding : layout.bindings) {
        const bool uniform = binding.kind == VC::DescriptorKind::UniformBuffer;
        if (!uniform && binding.kind != VC::DescriptorKind::StorageBuffer) {
            continue;
        }
        const u32 stage = static_cast<u32>(binding.stage);
        const u64 hash = stage < STAGE_COUNT ? ProfStageHash(stage) : 0;
        const u64 key = hash != 0 ? CaptureNativeKey(*frame, stage, hash) : 0;
        for (u32 i = 0; i < binding.count; ++i, ++info_index) {
            if (info_index >= scratch_buffers.size()) {
                return;
            }
            const VkDescriptorBufferInfo& info = scratch_buffers[info_index];
            const u32 slot = binding.slot + i;
            BufferType type = uniform ? BufferType::Uniform : BufferType::Storage;
            BufferBinding game{};
            if (uniform) {
                switch (binding.role) {
                case VC::DescriptorRole::DriverTable:
                    type = BufferType::DriverBank;
                    break;
                case VC::DescriptorRole::HandleTable:
                    type = BufferType::HandleTable;
                    break;
                case VC::DescriptorRole::ProgramConstants:
                    type = BufferType::ProgramConstants;
                    break;
                default:
                    if (slot < stages[stage].uniform.size()) {
                        game = stages[stage].uniform[slot];
                    }
                    if (slot + VC::FirstUniformBank == VC::PushConstantBank &&
                        game.size == 0) {
                        type = BufferType::PushConstants;
                    }
                    break;
                }
            } else {
                game = ResolveStorageBinding(binding, i);
            }
            u64 bound = info.range;
            if (bound == VK_WHOLE_SIZE) {
                const auto& words = stage < STAGE_COUNT ? pipe.stages[stage].program_constants
                                                        : nullptr;
                bound = type == BufferType::ProgramConstants && words
                            ? words->size() * sizeof(u32)
                            : 0;
            }
            std::string source;
            u64 device = 0;
            if (info.buffer == resources.DummyBuffer()) {
                source = "dummy";
            } else if (info.buffer == resources.SinkBuffer()) {
                source = "sink";
            } else if (type != BufferType::Uniform && type != BufferType::Storage) {
                source = type == BufferType::ProgramConstants ? "pipeline" : "arena";
            } else {
                const DrawPlan::RangeUse* use = nullptr;
                for (const DrawPlan::RangeUse& range : draw_plan.ranges) {
                    if (range.info_index == info_index) {
                        use = &range;
                        break;
                    }
                }
                if (use != nullptr) {
                    device = use->pool->address + use->offset;
                }
                if (use != nullptr && use->redirected) {
                    const size_t shadow =
                        FindShadow(*use->pool, use->offset, use->offset + use->size);
                    source = shadow == shadows.size() ? "vram_mirror"
                             : shadows[shadow].mirror ? "vram_mirror_entry"
                                                      : "shadow";
                } else if (use != nullptr) {
                    source = use->direct_imported ? "imported_direct"
                                                  : BackingSource(use->pool->backing);
                } else if (uniform && usnap.Active() && game.address != 0 &&
                           usnap.Find(game.address, bound) != UniformSnapshotView::npos) {
                    source = "uniform_snapshot";
                } else {
                    source = "arena_copy";
                }
            }
            std::string tags = fmt::format(
                R"("kind":"buffer",{},"stage":{},"stage_name":"{}","shader":"{:016x}",)"
                R"("key":"{}","type":"{}","index":{},"written":{},"gpu_addr":"{:#x}",)"
                R"("device_addr":"{:#x}","guest_size":{},"bound_size":{},"source":"{}",)"
                R"("host":"{:#x}","host_offset":{},"timing":"{}")",
                owner, stage, stage < STAGE_COUNT ? STAGE_NAMES[stage] : "?", hash,
                key != 0 ? fmt::format("{:016x}", key) : std::string{}, BufferTypeName(type),
                slot, !uniform && binding.is_written, game.address, device, game.size, bound,
                source, HandleOf(info.buffer), info.offset, timing);
            const DebugBufferKey dedupe{hash, static_cast<u32>(type), slot, HandleOf(info.buffer),
                                        info.offset, bound};
            if (source == "dummy" || source == "sink") {
                if (frame->FirstBufferUse(dedupe)) {
                    frame->NoteSkippedBuffer(std::move(tags), "unbound");
                }
                continue;
            }
            CaptureBufferRange(frame, info.buffer, info.offset, bound, dedupe, std::move(tags));
        }
    }
}

void DrawContext::CaptureBufferRange(const std::shared_ptr<DebugCaptureFrame>& frame,
                                     VkBuffer buffer, u64 offset, u64 bound_size,
                                     const DebugBufferKey& key, std::string tags) {
    if (!frame->FirstBufferUse(key)) {
        return;
    }
    const u64 size = (std::min<u64>)(bound_size, frame->Options().buffer_max_bytes);
    tags += fmt::format(R"(,"size":{})", size);
    if (buffer == VK_NULL_HANDLE || size == 0) {
        frame->NoteSkippedBuffer(std::move(tags), "empty");
        return;
    }
    if (const auto index = frame->ReserveBuffer(std::move(tags), static_cast<size_t>(size))) {
        capture_buffers.push_back({frame, {buffer, offset, size, *index}});
    }
}

void DrawContext::CaptureFlushBuffers() {
    if (capture_buffers.empty() || pass_open || host == nullptr) {
        return;
    }
    const std::shared_ptr<DebugCaptureFrame> frame = impl.CollectingCaptureShared();
    std::vector<DebugBufferCopy> copies;
    copies.reserve(capture_buffers.size());
    for (CaptureBuffer& item : capture_buffers) {
        if (item.frame == frame) {
            copies.push_back(item.copy);
        } else if (item.frame) {
            item.frame->FailReadback(item.copy.index);
        }
    }
    capture_buffers.clear();
    if (frame && !copies.empty()) {
        host->HostDebugCaptureBuffers(copies, frame);
    }
}

void DrawContext::CaptureDropBuffers() {
    for (CaptureBuffer& item : capture_buffers) {
        if (item.frame) {
            item.frame->FailReadback(item.copy.index);
        }
    }
    capture_buffers.clear();
}

u64 DrawContext::CaptureNativeKey(DebugCaptureFrame& frame, u32 stage, u64 hash) {
    if (hash == 0) {
        return 0;
    }
    if (const auto cached = frame.CachedKey(hash)) {
        return *cached;
    }
    u64 key = 0;
    const auto it = impl.programs.find(stages[stage].program_serial);
    if (stage < VC::PROGRAM_STAGES && it != impl.programs.end() && it->second) {
        const VC::ProgramDesc& program = *it->second;
        if (!program.control[stage].empty() && !program.code[stage].empty()) {
            try {
                const auto lowered = VC::PrepareNvnProgram(VC::NvnProgramBinary{
                    static_cast<VC::ShaderStage>(stage),
                    std::span<const u8>{program.control[stage]},
                    std::span<const u8>{program.code[stage]}});
                if (lowered && lowered->error.empty()) {
                    key = lowered->native_key;
                }
            } catch (const std::exception&) {
                key = 0;
            }
        }
    }
    frame.SetKey(hash, key);
    return key;
}

std::string DrawContext::CaptureBufferSource(const BufferRef& ref, VkBuffer bound,
                                             const char* copied) const {
    if (bound == resources.DummyBuffer()) {
        return "dummy";
    }
    if (bound == resources.SinkBuffer()) {
        return "sink";
    }
    if (ref.pool == nullptr) {
        return "arena";
    }
    if (ref.direct_imported) {
        return "imported_direct";
    }
    if (bound != ref.pool->Handle()) {
        return copied;
    }
    return BackingSource(ref.pool->backing);
}

void DrawContext::CaptureOnPassEnd(BreakCause cause) {
    CaptureFlushBuffers();
    const bool closes_group =
        cause == BreakCause::SetRenderTargets || cause == BreakCause::SegmentEnd;
    if (closes_group) {
        capture_preparing = false;
    }
    if (capture_preparing) {
        return;
    }
    CaptureFlushSampled();
    if (closes_group) {
        CaptureFlushPass();
    }
}

void DrawContext::CaptureFlushPass() {
    if (!capture_pass) {
        return;
    }
    CapturePass pass = std::move(*capture_pass);
    capture_pass.reset();
    if (pass.frame.get() != impl.CollectingCapture()) {
        return;
    }
    DebugCaptureFrame& frame = *pass.frame;
    const u32 index = frame.passes++;
    const std::string shaders = DebugCaptureShaderList(pass.hashes, pass.keys);
    for (const CaptureTarget& target : pass.targets) {
        CaptureImage(pass.frame, *target.storage, nullptr, target.level, target.layer,
                     target.stencil, false,
                     fmt::format("pass{:03}_d{}-{}_rt{}", index, pass.first_draw, frame.draws,
                                 target.slot),
                     fmt::format(R"("kind":"pass","pass":{},"first_draw":{},"draw_count":{},)"
                                 R"("slot":{},{})",
                                 index, pass.first_draw, frame.draws - pass.first_draw,
                                 target.slot, shaders));
    }
}

void DrawContext::CaptureNoteSampled() {
    DebugCaptureFrame* const frame = impl.CollectingCapture();
    capture_preparing = true;
    capture_sampled.resize((std::min)(capture_sampled.size(), capture_sampled_released));
    if (frame == nullptr || !frame->Options().sampled) {
        return;
    }
    const u32 pass = frame->passes;
    for (const DrawPlan::ImageDiagnostic& note : draw_plan.diagnostics) {
        const DrawPlan::ImageBinding& binding = draw_plan.bindings[note.binding];
        if (binding.is_image || binding.texture == nullptr || !binding.texture->storage ||
            !frame->WantSampled(note.texture_id) ||
            !frame->FirstSampledUse(pass, binding.texture->storage.get(), binding.key.base_level,
                                    binding.key.base_layer)) {
            continue;
        }
        const Texture* const game = note.game_texture && note.game_texture->storage
                                        ? note.game_texture.get()
                                        : binding.texture;
        const u32 index = capture_sampled_index++;
        capture_sampled.push_back({
            .frame = frame,
            .storage = binding.texture->storage,
            .game = game->storage,
            .level = binding.key.base_level,
            .layer = binding.key.base_layer,
            .base = fmt::format("pass{:03}_tex{:02}_s{}_tic{}", pass, index, note.stage,
                                note.texture_id),
            .tags = fmt::format(
                R"("kind":"sampled","pass":{},"draw":{},"stage":{},"tic":{},"index":{},)"
                R"("slot":{},"nvn_format":"{}"{})",
                pass, frame->draws, note.stage, note.texture_id, index, note.slot,
                DiagTextures::NvnFormatName(game->storage->desc.format),
                binding.scratch ? R"(,"source":"feedback_copy")" : ""),
        });
    }
}

void DrawContext::CaptureFlushSampled() {
    if (capture_sampled.empty()) {
        return;
    }
    const size_t ready = (std::min)(capture_sampled_released, capture_sampled.size());
    std::shared_ptr<DebugCaptureFrame> frame = impl.CollectingCaptureShared();
    if (frame) {
        for (size_t i = 0; i < ready; ++i) {
            CaptureSampled& item = capture_sampled[i];
            if (item.frame != frame.get()) {
                continue;
            }
            CaptureImage(frame, *item.storage, item.game.get(), item.level, item.layer, false,
                         true, std::move(item.base), std::move(item.tags));
        }
    }
    capture_sampled.erase(capture_sampled.begin(), capture_sampled.begin() + ready);
    capture_sampled_released = 0;
}

void DrawContext::CaptureOnDispatch(u64 hash) {
    std::shared_ptr<DebugCaptureFrame> frame = impl.CollectingCaptureShared();
    if (!frame) {
        return;
    }
    const u32 dispatch = frame->dispatches++;
    const std::string shaders = DebugCaptureShaderList(
        std::array{hash}, std::array{CaptureNativeKey(*frame, STAGE_COMPUTE, hash)});
    if (frame->Options().sampled) {
        u32 index = 0;
        for (const DrawPlan::ImageDiagnostic& note : draw_plan.diagnostics) {
            const DrawPlan::ImageBinding& binding = draw_plan.bindings[note.binding];
            if (binding.is_image || binding.texture == nullptr || !binding.texture->storage ||
                !frame->WantSampled(note.texture_id) ||
                !frame->FirstSampledUse((u64{1} << 63) | hash, binding.texture->storage.get(),
                                        binding.key.base_level, binding.key.base_layer)) {
                continue;
            }
            const Texture* const game = note.game_texture && note.game_texture->storage
                                            ? note.game_texture.get()
                                            : binding.texture;
            CaptureImage(frame, *binding.texture->storage, game->storage.get(),
                         binding.key.base_level, binding.key.base_layer, false, true,
                         fmt::format("dispatch{:04}_{:016x}_tex{:02}_tic{}", dispatch, hash, index,
                                     note.texture_id),
                         fmt::format(R"("kind":"sampled","dispatch":{},"after_draws":{},)"
                                     R"("stage":{},"tic":{},"index":{},"slot":{},)"
                                     R"("nvn_format":"{}",{})",
                                     dispatch, frame->draws, note.stage, note.texture_id, index,
                                     note.slot,
                                     DiagTextures::NvnFormatName(game->storage->desc.format),
                                     shaders));
            ++index;
        }
    }
    u32 slot = 0;
    for (const DrawPlan::ImageBinding& binding : draw_plan.bindings) {
        if (!binding.is_image || binding.texture == nullptr || !binding.texture->storage ||
            binding.use_index >= draw_plan.images.size() ||
            !draw_plan.images[binding.use_index].write) {
            continue;
        }
        CaptureImage(frame, *binding.texture->storage, nullptr, binding.key.base_level,
                     binding.key.base_layer, false, false,
                     fmt::format("dispatch{:04}_{:016x}_img{}", dispatch, hash, slot),
                     fmt::format(R"("kind":"dispatch","dispatch":{},"after_draws":{},"slot":{},{})",
                                 dispatch, frame->draws, slot, shaders));
        ++slot;
    }
}

void DrawContext::CaptureImage(const std::shared_ptr<DebugCaptureFrame>& frame, Storage& s,
                               const Storage* game, u32 level, u32 layer, bool stencil_plane,
                               bool sampled, std::string base, std::string tags) {
    const HostFormat& format = s.host;
    if (stencil_plane && !format.stencil) {
        return;
    }
    DebugCaptureImage image;
    image.tags = std::move(tags);
    image.format = format.pixel_format;
    image.width = (std::max)(s.extent.width >> level, 1u);
    image.height = (std::max)(s.extent.height >> level, 1u);
    image.level = level;
    image.layer = layer;
    image.rescaled = s.scale_owner != nullptr;
    const Storage& owner = game != nullptr ? *game : s.scale_owner != nullptr ? *s.scale_owner : s;
    if (const auto it = impl.pools.find(owner.pool_serial); it != impl.pools.end() && it->second) {
        image.gpu_addr = it->second->address + owner.pool_offset;
    }
    const size_t texels = static_cast<size_t>(image.width) * image.height;
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    if (s.samples != VK_SAMPLE_COUNT_1_BIT) {
        image.skipped = "msaa";
    } else if (!s.image || s.image_failed) {
        image.skipped = "no_image";
    } else if (!s.contents_valid) {
        image.skipped = "empty";
    } else if (stencil_plane) {
        aspect = VK_IMAGE_ASPECT_STENCIL_BIT;
        image.depth_encoding = DebugDepthEncoding::Stencil8;
        image.bytes = texels;
    } else if (format.depth) {
        aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
        switch (format.format) {
        case VK_FORMAT_D16_UNORM:
        case VK_FORMAT_D16_UNORM_S8_UINT:
            image.depth_encoding = DebugDepthEncoding::Unorm16;
            image.bytes = texels * 2;
            break;
        case VK_FORMAT_X8_D24_UNORM_PACK32:
        case VK_FORMAT_D24_UNORM_S8_UINT:
            image.depth_encoding = DebugDepthEncoding::Unorm24;
            image.bytes = texels * 4;
            break;
        case VK_FORMAT_D32_SFLOAT:
        case VK_FORMAT_D32_SFLOAT_S8_UINT:
            image.depth_encoding = DebugDepthEncoding::Float32;
            image.bytes = texels * 4;
            break;
        default:
            image.skipped = "host_format";
            break;
        }
    } else if (BcStandinBlockBytes(format) != 0 ||
               (VideoCore::Surface::IsPixelFormatBCn(format.pixel_format) &&
                !format.needs_transcode)) {
        if (!sampled) {
            image.skipped = "format";
        } else {
            image.host_blocks =
                BcStandinBlockBytes(format) != 0 ? StandinBlocks(format) : format.pixel_format;
            image.bytes = static_cast<size_t>((image.width + 3) / 4) * ((image.height + 3) / 4) *
                          VideoCore::Surface::BytesPerBlock(*image.host_blocks);
        }
    } else if (format.needs_transcode ||
               VideoCore::Surface::DefaultBlockWidth(format.pixel_format) != 1 ||
               VideoCore::Surface::DefaultBlockHeight(format.pixel_format) != 1) {
        image.skipped = "format";
    } else if (UnormOf(MaxwellToVK::SurfaceFormat(impl.device, FormatType::Optimal, true,
                                                  format.pixel_format)
                           .format) != UnormOf(format.format)) {
        image.skipped = "host_format";
    } else {
        image.bytes = texels * VideoCore::Surface::BytesPerBlock(format.pixel_format);
    }
    const size_t sampled_max = frame->Options().sampled_max_bytes;
    if (image.skipped.empty() && sampled && sampled_max != 0 && image.bytes > sampled_max) {
        image.skipped = "size";
    }
    if (image.skipped.empty() && image.bytes == 0) {
        image.skipped = "empty";
    }
    const size_t bytes = image.bytes;
    if (const auto index = frame->Reserve(std::move(base), std::move(image))) {
        host->HostDebugCaptureImage(s, level, layer, aspect, frame, *index, bytes);
    }
}

}
