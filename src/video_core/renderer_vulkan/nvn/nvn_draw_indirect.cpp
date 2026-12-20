// SPDX-FileCopyrightText: Copyright (c) 2026 seedds (nxnative)
// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT


#include <cstring>
#include <algorithm>
#include <string>

#include <fmt/format.h>

#include "video_core/renderer_vulkan/nvn/nvn_draw.h"
#include "video_core/renderer_vulkan/nvn/nvn_quad_indirect.h"

namespace Vulkan::Nvn {
namespace {

constexpr u32 ARRAYS_COMMAND_SIZE = 16;
constexpr u32 ELEMENTS_COMMAND_SIZE = 20;
constexpr u32 COUNT_SIZE = 4;

bool NeedsGeneratedIndices(u32 mode) {
    return mode == 7 || mode == 8 || mode == 2;
}

struct IndirectCall {
    std::string_view op;
    u32 mode;
    u32 command_size;
    u32 max_draws;
    u32 stride;
    u64 indirect;
    u64 count_address;
    bool quads_converted{};
};

bool ResolveArguments(DrawContext& context, DrawHost& host, const IndirectCall& call,
                      BufferRef& args, BufferRef& count, u64& args_size) {
    Context::Impl& impl = context.GetImpl();
    const auto drop = [&](const std::string& reason) {
        impl.stats.indirect_unsupported.fetch_add(1, std::memory_order_relaxed);
        host.HostUnsupported(call.op, reason);
        return false;
    };
    if (NeedsGeneratedIndices(call.mode) && !call.quads_converted) {
        return drop(fmt::format("indirect draw of primitive {}: the host converts it with indices "
                                "that depend on the GPU-written count",
                                call.mode));
    }
    const bool counted = call.count_address != 0;
    if (counted && !impl.device.IsKhrDrawIndirectCountSupported()) {
        return drop("a draw count in memory needs VK_KHR_draw_indirect_count");
    }
    if (call.max_draws > 1 && !impl.device.IsMultiDrawIndirectSupported()) {
        return drop("several indirect draws in one call need the multiDrawIndirect feature");
    }
    if (call.max_draws > 1 &&
        (call.stride % 4 != 0 || call.stride < call.command_size)) {
        return drop(fmt::format("indirect draw stride {} is not a multiple of 4 that holds a "
                                "{}-byte command",
                                call.stride, call.command_size));
    }
    args_size = static_cast<u64>(call.max_draws - 1) * call.stride + call.command_size;
    using Policy = DrawContext::ShadowPolicy;
    if (!context.ResolveBuffer(call.indirect, args_size, false, args, Policy::Defer) ||
        !args.buffer) {
        host.HostFailed(call.op, fmt::format("indirect arguments {:#x} (+{:#x}) are not in a pool",
                                             call.indirect, args_size));
        return false;
    }
    if (counted && (!context.ResolveBuffer(call.count_address, COUNT_SIZE, false, count,
                                           Policy::Defer) ||
                    !count.buffer)) {
        host.HostFailed(call.op, fmt::format("draw count {:#x} is not in a pool", call.count_address));
        return false;
    }
    context.ResolveIndirectSource(args, args_size);
    if (counted) {
        context.ResolveIndirectSource(count, COUNT_SIZE);
    }
    return true;
}

}

void DrawContext::OrderIndirectArguments(const BufferRef& args, u64 args_size,
                                         const BufferRef& count, bool has_count,
                                         BufferRef* index) {
    const auto refresh = [&](const BufferRef& ref, u64 size) {
        if (ref.pool != nullptr && !ref.direct_imported &&
            ref.pool->backing == Pool::Backing::Mirror &&
            host->HostMirrorNeedsUpload(*ref.pool, ref.pool_offset, size)) {
            EndPass(BreakCause::IndirectUpload);
            host->HostUploadRange(*ref.pool, ref.pool_offset, size);
        }
    };
    refresh(args, args_size);
    if (has_count) {
        refresh(count, COUNT_SIZE);
    }
    if (index != nullptr) {
        refresh(*index, index->range);
    }
    if (pass_open && pass_buffer_writes) {
        EndPass(BreakCause::PassBufferWrites);
        host->HostMarkWritten();
    }
    const auto reported = [&](const BufferRef& ref, u64 size) {
        return ref.pool != nullptr && host->HostReportPending(*ref.pool, ref.pool_offset, size);
    };
    if (host->HostReportsPending() &&
        (reported(args, args_size) || (has_count && reported(count, COUNT_SIZE)) ||
         (index != nullptr && reported(*index, index->range)))) {
        if (pass_open) {
            EndPass(BreakCause::ReportRead);
        }
        host->HostResolveCounterBatch();
    }
}

void DrawContext::NoteIndirectReads(const BufferRef* args, u64 args_size,
                                    const BufferRef* count) {
    if (args != nullptr && args->pool != nullptr) {
        pass_reads.NoteRead(args->pool, args->pool_offset, args->pool_offset + args_size);
    }
    if (count != nullptr && count->pool != nullptr) {
        pass_reads.NoteRead(count->pool, count->pool_offset, count->pool_offset + COUNT_SIZE);
    }
}

void DrawContext::DrawIndirect(const VC::DrawPayload& p) {
    const bool counted = p.count_address != 0;
    QuadIndirectGpu* const quads = p.mode == 7 ? impl.QuadIndirect() : nullptr;
    const IndirectCall call{
        .op = "DrawIndirect",
        .mode = p.mode,
        .command_size = ARRAYS_COMMAND_SIZE,
        .max_draws = counted ? p.max_draws : 1,
        .stride = p.stride != 0 ? p.stride : ARRAYS_COMMAND_SIZE,
        .indirect = p.indirect,
        .count_address = p.count_address,
        .quads_converted = quads != nullptr,
    };
    if (call.max_draws == 0) {
        return;
    }
    BufferRef args;
    BufferRef count;
    u64 args_size = 0;
    if (!ResolveArguments(*this, *host, call, args, count, args_size)) {
        return;
    }
    if (Debug::Tracing()) {
        dbg_call = {};
        dbg_call.indirect = p.indirect;
        if (const u8* bytes = impl.GuestPointer(p.indirect, 16)) {
            std::memcpy(dbg_call.args, bytes, 16);
            dbg_call.args_read = true;
        }
        dbg_call.count = dbg_call.args[0];
        dbg_call.instances = dbg_call.args[1];
        dbg_call.first = dbg_call.args[2];
    }
    OrderIndirectArguments(args, args_size, count, counted, nullptr);
    if (impl.debug_capture) [[unlikely]] {
        capture_call = {.mode = p.mode,
                        .indirect = p.indirect,
                        .count_address = p.count_address,
                        .max_draws = call.max_draws,
                        .stride = call.stride,
                        .args = args,
                        .args_size = args_size,
                        .count_ref = count,
                        .quads_converted = quads != nullptr};
    }
    if (quads != nullptr) {
        if (args.offset % sizeof(u32) != 0 || call.stride % sizeof(u32) != 0) {
            impl.stats.indirect_unsupported.fetch_add(1, std::memory_order_relaxed);
            host->HostUnsupported(call.op, "quad arguments not aligned to 4 bytes");
            return;
        }
        const u64 alignment = (std::max<u64>)(impl.device.GetStorageBufferAlignment(), 4);
        const u64 base = args.offset / alignment * alignment;
        const u64 range = args.offset - base +
                          (call.max_draws > 0 ? static_cast<u64>(call.max_draws - 1) * call.stride
                                              : 0) +
                          QUAD_ARRAYS_COMMAND_SIZE;
        if (range > impl.device.GetMaxStorageBufferRange()) {
            impl.stats.indirect_unsupported.fetch_add(1, std::memory_order_relaxed);
            host->HostUnsupported(call.op, "quad arguments exceed maxStorageBufferRange");
            return;
        }
        EndPass(BreakCause::MeshIndirectConvert);
        u8* unused = nullptr;
        const BufferRef converted =
            AllocArena(static_cast<u64>(call.max_draws) * QUAD_INDEXED_COMMAND_SIZE,
                       impl.device.GetStorageBufferAlignment(), &unused);
        if (!converted.buffer) {
            host->HostFailed(call.op, "no arena space for the converted arguments");
            return;
        }
        host->HostMarkWritten();
        host->HostFlushBarrier();
        quads->Convert(host->HostCmd(), args.buffer, args.offset, call.stride, call.max_draws,
                       converted.buffer, converted.offset);
        host->HostMarkWritten();
        if (!host->HostBeginRenderCondition()) {
            return;
        }
        PreparedDraw prepared;
        HostIndex host_index;
        if (PrepareDraw(p.mode, 0, nullptr, prepared, host_index)) {
            vk::CommandBuffer cmd = host->HostCmd();
            cmd.BindIndexBuffer(quads->IndexBuffer(), 0, VK_INDEX_TYPE_UINT32);
            bound_state.ForgetIndexBuffer();
            if (counted) {
                cmd.DrawIndexedIndirectCount(converted.buffer, converted.offset, count.buffer,
                                             count.offset, call.max_draws,
                                             QUAD_INDEXED_COMMAND_SIZE);
                impl.stats.indirect_counted_draws.fetch_add(1, std::memory_order_relaxed);
            } else {
                cmd.DrawIndexedIndirect(converted.buffer, converted.offset, 1,
                                        QUAD_INDEXED_COMMAND_SIZE);
            }
            NoteIndirectReads(nullptr, 0, counted ? &count : nullptr);
            impl.stats.indirect_draws.fetch_add(1, std::memory_order_relaxed);
        }
        host->HostEndRenderCondition();
        return;
    }
    if (!host->HostBeginRenderCondition()) {
        return;
    }
    PreparedDraw prepared;
    HostIndex host_index;
    if (PrepareDraw(p.mode, 0, nullptr, prepared, host_index)) {
        vk::CommandBuffer cmd = host->HostCmd();
        if (counted) {
            cmd.DrawIndirectCount(args.buffer, args.offset, count.buffer, count.offset,
                                  call.max_draws, call.stride);
            impl.stats.indirect_counted_draws.fetch_add(1, std::memory_order_relaxed);
        } else {
            cmd.DrawIndirect(args.buffer, args.offset, 1, call.stride);
        }
        NoteIndirectReads(&args, args_size, counted ? &count : nullptr);
        impl.stats.indirect_draws.fetch_add(1, std::memory_order_relaxed);
    }
    host->HostEndRenderCondition();
}

void DrawContext::DrawIndexedIndirect(const VC::DrawIndexedPayload& p) {
    const bool counted = p.count_address != 0;
    const IndirectCall call{
        .op = "DrawIndexedIndirect",
        .mode = p.mode,
        .command_size = ELEMENTS_COMMAND_SIZE,
        .max_draws = counted ? p.max_draws : 1,
        .stride = p.stride != 0 ? p.stride : ELEMENTS_COMMAND_SIZE,
        .indirect = p.indirect,
        .count_address = p.count_address,
    };
    if (call.max_draws == 0) {
        return;
    }
    BufferRef args;
    BufferRef count;
    u64 args_size = 0;
    if (!ResolveArguments(*this, *host, call, args, count, args_size)) {
        return;
    }
    if (p.index_type == 0 && !impl.device.IsExtIndexTypeUint8Supported()) {
        impl.stats.indirect_unsupported.fetch_add(1, std::memory_order_relaxed);
        host->HostUnsupported(call.op, "8-bit indices need VK_EXT_index_type_uint8 (an indirect "
                                       "draw cannot widen them on the CPU)");
        return;
    }
    BufferRef index;
    if (!ResolveBuffer(p.index_address, 1, false, index) || index.pool == nullptr) {
        host->HostFailed(call.op, fmt::format("index buffer {:#x} is not in a pool",
                                              p.index_address));
        return;
    }
    index.range = index.pool->size - index.pool_offset;
    if (p.count != 0) {
        index.range = (std::min<u64>)(index.range, p.count);
    }
    if (index.direct_imported &&
        index.pool->FindSplitRun(index.pool_offset, index.range) == nullptr) {
        index.buffer = index.pool->Handle();
        index.offset = index.pool_offset;
        index.direct_imported = false;
    }
    if (Debug::Tracing()) {
        dbg_call = {};
        dbg_call.indexed = true;
        dbg_call.index_address = p.index_address;
        dbg_call.indirect = p.indirect;
        dbg_call.count_address = p.count_address;
        dbg_call.max_draws = p.max_draws;
        dbg_call.stride = p.stride;
        dbg_call.args_backing = args.pool ? static_cast<s32>(args.pool->backing) : -1;
        dbg_call.args_flags = args.pool ? args.pool->flags : 0;
        if (const u8* bytes = impl.GuestPointer(p.indirect, sizeof(dbg_call.args))) {
            std::memcpy(dbg_call.args, bytes, sizeof(dbg_call.args));
            dbg_call.args_read = true;
        }
        dbg_call.count = dbg_call.args[0];
        dbg_call.instances = dbg_call.args[1];
        dbg_call.first = static_cast<s32>(dbg_call.args[3]);
        if (dbg_call.args[0] != 0 && watch_indirect_hint == 0) {
            watch_indirect_hint = p.indirect;
        }
    }
    OrderIndirectArguments(args, args_size, count, counted, &index);
    if (impl.debug_capture) [[unlikely]] {
        capture_call = {.mode = p.mode,
                        .indexed = true,
                        .index_type = p.index_type,
                        .index_address = p.index_address,
                        .indirect = p.indirect,
                        .count_address = p.count_address,
                        .max_draws = call.max_draws,
                        .stride = call.stride,
                        .args = args,
                        .args_size = args_size,
                        .count_ref = count};
    }
    if (!host->HostBeginRenderCondition()) {
        return;
    }
    IndexRange range{p.index_address, index.range, p.index_type, true};
    PreparedDraw prepared;
    HostIndex host_index;
    if (PrepareDraw(p.mode, 0, &range, prepared, host_index)) {
        vk::CommandBuffer cmd = host->HostCmd();
        if (counted) {
            cmd.DrawIndexedIndirectCount(args.buffer, args.offset, count.buffer, count.offset,
                                         call.max_draws, call.stride);
            impl.stats.indirect_counted_draws.fetch_add(1, std::memory_order_relaxed);
        } else {
            cmd.DrawIndexedIndirect(args.buffer, args.offset, 1, call.stride);
        }
        NoteIndirectReads(&args, args_size, counted ? &count : nullptr);
        impl.stats.indirect_draws.fetch_add(1, std::memory_order_relaxed);
    }
    host->HostEndRenderCondition();
}

void DrawContext::DrawMeshTasksIndirect(const VC::DrawMeshTasksPayload& p) {
    const bool counted = p.count_address != 0;
    const u32 command_size = p.dims == 3 ? MESH_TASKS_3D_COMMAND_SIZE : MESH_TASKS_1D_COMMAND_SIZE;
    const IndirectCall call{
        .op = p.dims == 3 ? "DrawMeshTasks3DIndirect" : "DrawMeshTasksIndirect",
        .mode = MESH_DRAW_MODE,
        .command_size = command_size,
        .max_draws = p.max_draws,
        .stride = p.stride != 0 ? p.stride : command_size,
        .indirect = p.indirect,
        .count_address = p.count_address,
    };
    if (call.max_draws == 0) {
        return;
    }
    const u64 bank_size =
        VC::DriverMeshIndirectTable + u64{call.max_draws} * VC::DriverMeshIndirectStride;
    if (bank_size > impl.device.GetMaxUniformBufferRange()) {
        impl.stats.indirect_unsupported.fetch_add(1, std::memory_order_relaxed);
        host->HostUnsupported(call.op, "draw parameters exceed maxUniformBufferRange");
        return;
    }
    BufferRef args;
    BufferRef count;
    u64 args_size = 0;
    if (!ResolveArguments(*this, *host, call, args, count, args_size)) {
        return;
    }
    MeshIndirectGpu* const converter = impl.MeshIndirect();
    if (converter == nullptr || args.offset % sizeof(u32) != 0 || call.stride % sizeof(u32) != 0) {
        ++counters.draws;
        ++counters.draws_skipped;
        impl.stats.indirect_unsupported.fetch_add(1, std::memory_order_relaxed);
        host->HostUnsupported(call.op, converter == nullptr
                                           ? "the argument conversion shader is unavailable"
                                           : "arguments not aligned to 4 bytes");
        return;
    }
    const u64 storage_alignment = (std::max<u64>)(impl.device.GetStorageBufferAlignment(), 4);
    if (args.offset % storage_alignment + args_size > impl.device.GetMaxStorageBufferRange()) {
        impl.stats.indirect_unsupported.fetch_add(1, std::memory_order_relaxed);
        host->HostUnsupported(call.op, "draw arguments exceed maxStorageBufferRange");
        return;
    }
    if (Debug::Tracing()) {
        dbg_call = {};
        dbg_call.indirect = p.indirect;
        dbg_call.count_address = p.count_address;
        dbg_call.max_draws = call.max_draws;
        dbg_call.stride = call.stride;
        dbg_call.args_backing = args.pool ? static_cast<s32>(args.pool->backing) : -1;
        dbg_call.args_flags = args.pool ? args.pool->flags : 0;
        if (const u8* bytes = impl.GuestPointer(p.indirect, command_size)) {
            std::memcpy(dbg_call.args, bytes, command_size);
            dbg_call.args_read = true;
        }
        dbg_call.count = dbg_call.args[0];
        dbg_call.instances = 1;
        dbg_call.first = p.dims == 3 ? 0 : dbg_call.args[1];
        if (watch_indirect_hint == 0) {
            watch_indirect_hint = p.indirect;
        }
    }
    OrderIndirectArguments(args, args_size, count, counted, nullptr);
    if (impl.debug_capture) [[unlikely]] {
        capture_call = {.mode = MESH_DRAW_MODE,
                        .mesh = true,
                        .indirect = p.indirect,
                        .count_address = p.count_address,
                        .max_draws = call.max_draws,
                        .stride = call.stride,
                        .args = args,
                        .args_size = args_size,
                        .count_ref = count,
                        .mesh_dims = p.dims};
    }
    const BufferRef converted =
        AllocArena(static_cast<u64>(call.max_draws) * MESH_TASKS_3D_COMMAND_SIZE,
                   impl.device.GetStorageBufferAlignment(), nullptr);
    u8* bank_cpu = nullptr;
    const u64 alignment = (std::max)(impl.device.GetUniformBufferAlignment(), storage_alignment);
    const BufferRef bank = AllocArena(bank_size, alignment, &bank_cpu);
    if (!converted.buffer) {
        EndPass(BreakCause::MeshIndirectConvert);
        host->HostFailed(call.op, "no arena space for the converted arguments");
        return;
    }
    if (!bank.buffer) {
        EndPass(BreakCause::MeshIndirectConvert);
        host->HostFailed(call.op, "no arena space for the mesh indirect bank");
        return;
    }
    const auto& limits = impl.device.MeshShaderProperties();
    const auto program = impl.programs.find(stages[STAGE_TASK].program_serial);
    const bool task = program != impl.programs.end() &&
                      ((program->second->stage_mask >> STAGE_TASK) & 1);
    const u32 largest_group_count =
        task ? (std::min)(limits.maxTaskWorkGroupCount[0], limits.maxTaskWorkGroupTotalCount)
             : (std::min)(limits.maxMeshWorkGroupCount[0], limits.maxMeshWorkGroupTotalCount);
    bool converted_in_pass = false;
    if (pass_open && pass_render_pass != VK_NULL_HANDLE && !Debug::Tracing()) {
        converted_in_pass = converter->RecordGraphicsConvert(
            host->HostCmd(), pass_render_pass, pass_color_attachments, pass_samples, args.buffer,
            args.offset, call.stride, call.max_draws, p.dims, largest_group_count,
            converted.buffer, converted.offset, bank.buffer,
            bank.offset + VC::DriverMeshIndirectTable);
    }
    if (converted_in_pass) {
        NoteIndirectReads(&args, args_size, nullptr);
        const VkMemoryBarrier barrier{
            .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
            .pNext = nullptr,
            .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_READ_BIT |
                             VK_ACCESS_UNIFORM_READ_BIT,
        };
        host->HostCmd().PipelineBarrier(
            VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
            VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_TASK_SHADER_BIT_EXT |
                VK_PIPELINE_STAGE_MESH_SHADER_BIT_EXT,
            0, barrier);
        bound_pipeline = VK_NULL_HANDLE;
        bound_state.Reset();
        dynamic_dirty = ~0u;
        vertex_input_set = false;
        fixed_state_set = false;
        patch_control_points_set = false;
        blend_state_set = false;
        alpha_to_coverage_set = false;
        vertex_dirty = true;
    } else {
        EndPass(BreakCause::MeshIndirectConvert);
        host->HostMarkWritten();
        host->HostFlushBarrier();
        if (Debug::Tracing()) {
            DebugReadbackIndirect(p.indirect, args, command_size, counted ? &count : nullptr);
        }
        converter->Convert(host->HostCmd(), args.buffer, args.offset, call.stride, call.max_draws,
                           p.dims, largest_group_count, converted.buffer, converted.offset,
                           bank.buffer, bank.offset + VC::DriverMeshIndirectTable);
        host->HostMarkWritten();
    }
    if (!host->HostBeginRenderCondition()) {
        return;
    }
    mesh_indirect_bank = bank;
    mesh_indirect_bank_cpu = bank_cpu;
    mesh_indirect_dimensions = p.dims;
    PreparedDraw prepared;
    HostIndex host_index;
    if (PrepareDraw(MESH_DRAW_MODE, 0, nullptr, prepared, host_index)) {
        vk::CommandBuffer cmd = host->HostCmd();
        if (counted) {
            cmd.DrawMeshTasksIndirectCountEXT(converted.buffer, converted.offset, count.buffer,
                                              count.offset, call.max_draws,
                                              MESH_TASKS_3D_COMMAND_SIZE);
            impl.stats.indirect_counted_draws.fetch_add(1, std::memory_order_relaxed);
        } else {
            cmd.DrawMeshTasksIndirectEXT(converted.buffer, converted.offset, call.max_draws,
                                         MESH_TASKS_3D_COMMAND_SIZE);
        }
        NoteIndirectReads(nullptr, 0, counted ? &count : nullptr);
        impl.stats.indirect_draws.fetch_add(1, std::memory_order_relaxed);
        impl.stats.mesh_task_draws.fetch_add(1, std::memory_order_relaxed);
    }
    mesh_indirect_bank = {};
    mesh_indirect_bank_cpu = nullptr;
    mesh_indirect_dimensions = 0;
    host->HostEndRenderCondition();
}

}
