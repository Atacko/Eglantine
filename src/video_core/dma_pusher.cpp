// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstdio>
#include <string>
#include <vector>

#include "common/game_ids.h"
#include "common/scope_exit.h"
#include "common/settings.h"
#include "core/core.h"
#include "core/memory.h"
#include "video_core/nx2_profile.h"
#include "video_core/dma_pusher.h"
#include "video_core/control/channel_state.h"
#include "video_core/engines/kepler_compute.h"
#include "video_core/engines/maxwell_3d.h"
#include "video_core/gpu.h"
#include "video_core/gpu_split.h"
#include "video_core/guest_memory.h"
#include "video_core/memory_manager.h"
#include "video_core/nx2.h"
#include "video_core/nx2_perf.h"
#include "video_core/rasterizer_interface.h"

namespace Tegra {

constexpr u32 MacroRegistersStart = 0xE00;

bool DmaPusher::IsMemoryWriter(const Engines::EngineInterface& engine, Engines::EngineTypes type,
                               u32 method) {
    if (method >= MacroRegistersStart) {
        return type == Engines::EngineTypes::KeplerCompute ||
               type == Engines::EngineTypes::MaxwellDMA;
    }
    if (type == Engines::EngineTypes::KeplerCompute) {
        return static_cast<const Engines::KeplerCompute&>(engine).MayWriteMemory(method);
    }
    if (type == Engines::EngineTypes::MaxwellDMA) {
        return method < engine.execution_mask.size() && engine.execution_mask[method];
    }
    return false;
}
constexpr u32 ComputeInline = 0x6D;

DmaPusher::DmaPusher(Core::System& system_, MemoryManager& memory_manager_, Control::ChannelState& channel_state_)
    : system{system_}
    , memory_manager{memory_manager_}
    , channel_state{channel_state_}
    , signal_sync{false}
    , synced{false}
{}

DmaPusher::~DmaPusher() = default;

void DmaPusher::DispatchCalls() {
    front_lean = VideoCommon::FrontLeanEnabled();
    if (front_lean) {
        dispatch_program_id = system.GetApplicationProcessProgramID();
    }
    dma_state.is_last_call = true;
    while (system.IsPoweredOn()) {
        if (!Step()) {
            break;
        }
    }
    if (auto& split = VideoCommon::GpuSplit::Get(); split.Active()) {
        split.Defer(
            [gpu = &system.GPU()] {
                gpu->FlushCommands();
                gpu->OnCommandListEnd();
            },
            VideoCommon::GpuSplit::Effect::None, VideoCommon::GpuSplit::FastDrawNeutral);
        split.Publish();
        return;
    }
    system.GPU().FlushCommands();
    system.GPU().OnCommandListEnd();
}

bool DmaPusher::Step() {
    if (!ib_enable || dma_pushbuffer.empty()) {
        return false;
    }
    const u64 suspensions_before = suspensions.load(std::memory_order_relaxed);
    if (!puller.ResumeAcquire(*this)) {
        return false;
    }
    if (ResnapshotEnabled() && suspensions.load(std::memory_order_relaxed) != suspensions_before) {
        const u64 now = suspensions.load(std::memory_order_acquire);
        size_t first_entry = dma_pushbuffer_subindex;
        for (CommandList& list : dma_pushbuffer) {
            if (!list.submitted_offsets.empty()) {
                RefreshSnapshot(list, now, first_entry);
            }
            first_entry = 0;
        }
    }

    CommandList& command_list = dma_pushbuffer.front();

    const size_t prefetch_size = command_list.prefetch_command_list.size();
    const size_t command_list_size = command_list.command_lists.size();

    if (prefetch_size == 0 && command_list_size == 0) {
        dma_pushbuffer.pop_front();
        dma_pushbuffer_subindex = 0;
        return true;
    }

    if (prefetch_size > 0) {
        const std::span<const CommandHeader> commands{command_list.prefetch_command_list};
        command_resume_offset +=
            ProcessCommands(commands.subspan(command_resume_offset), command_resume_offset, true);
        if (puller.HasPendingAcquire()) {
            return false;
        }
        command_resume_offset = 0;
        dma_pushbuffer.pop_front();
        return true;
    }

    auto& current_command = command_list.command_lists[dma_pushbuffer_subindex];
    const CommandListHeader& header = current_command;
    dma_state.dma_get = header.addr;

    if (signal_sync && !synced) {
        std::unique_lock lk(sync_mutex);
        sync_cv.wait(lk, [this]() { return synced; });
        signal_sync = false;
        synced = false;
    }

    if (header.size > 0) {
        bool skip_record_read = false;
        if (header.sync && g_nx2_ampere.load(std::memory_order_relaxed)) {
            VideoCommon::GpuSplit::Get().NoteSync();
        }
        static const bool fetch_drain = std::getenv("EDEN_NX2_FETCH_DRAIN") != nullptr;
        if (fetch_drain && g_nx2_ampere.load(std::memory_order_relaxed)) {
            VideoCommon::GpuSplit::Get().Drain(VideoCommon::DrainSite::FetchDrain);
        }
        if (subchannels[dma_state.subchannel] && dma_state.method_count) {
            const auto engine = subchannel_type[dma_state.subchannel];
            const bool kepler_payload = engine == Engines::EngineTypes::KeplerCompute && dma_state.method == ComputeInline && dma_state.non_incrementing;
            const bool macro_payload = engine == Engines::EngineTypes::Maxwell3D && dma_state.method >= MacroRegistersStart;
            if (kepler_payload || macro_payload) {
                const size_t words = std::min<size_t>(dma_state.method_count, header.size);
                auto* const engine_state = subchannels[dma_state.subchannel];
                if (macro_payload && words == 5 && header.size == 5 &&
                    dma_state.method_count == 5 && command_resume_offset == 0 &&
                    VideoCommon::GpuSplit::Get().Active() &&
                    static_cast<Engines::Maxwell3D*>(engine_state)
                        ->FrontTakeIndirectRecord(dma_state.method, dma_state.dma_get)) {
                    skip_record_read = true;
                }
                if (auto& split = VideoCommon::GpuSplit::Get(); split.Active()) {
                    const bool front_3d_macro =
                        macro_payload && split.FrontMacros() &&
                        static_cast<Engines::Maxwell3D*>(engine_state)
                            ->GetNativeMacroEngine()
                            .native_turing;
                    if (!front_3d_macro) {
                        split.Defer(
                            [engine_state, memory = &memory_manager,
                             address = GPUVAddr{dma_state.dma_get}, bytes = words * sizeof(u32)] {
                                engine_state->current_dirty = memory->IsMemoryDirty(address, bytes);
                            },
                            VideoCommon::GpuSplit::Effect::None,
                            VideoCommon::GpuSplit::FastDrawNeutral);
                    }
                } else {
                    engine_state->current_dirty = memory_manager.IsMemoryDirty(dma_state.dma_get, words * sizeof(u32));
                }
            }
        }
        if (command_resume_offset == 0) {
            static const bool park_split_methods = std::getenv("EDEN_NX2_PARK_SPLIT_METHODS") != nullptr;
            if (g_nx2_ampere) {
                if (static u32 split_logs{}; dma_state.method_count != 0 && split_logs < 64) {
                    ++split_logs;
                    LOG_DEBUG(HW_GPU, "Split method {:#x} ({} left) on ch {}: next entry {:#x} size {} raw {:#x} (level bit {}, priv bit {}), expected {:#x}, parked {}",
                             dma_state.method, dma_state.method_count, channel_state.bind_id,
                             u64{header.addr}, u64{header.size}, header.raw, u64{header.is_push_buffer},
                             u64{header.allow_flush}, split_method_end, parked_methods.size());
                    std::array<u32, 8> next_words{};
                    std::array<u32, 4> prev_words{};
                    memory_manager.ReadBlockUnsafe(header.addr, next_words.data(),
                                             std::min<size_t>(header.size, 8) * sizeof(u32));
                    memory_manager.ReadBlockUnsafe(split_method_end - sizeof(prev_words), prev_words.data(),
                                             sizeof(prev_words));
                    LOG_DEBUG(HW_GPU, "  previous entry ends {:08x}; next entry starts {:08x}",
                              fmt::join(prev_words, " "), fmt::join(next_words, " "));
                }
                const bool park_call =
                    park_split_methods ||
                    (dma_state.method_count != 0 && dma_state.method < MacroRegistersStart &&
                     header.addr != split_method_end &&
                     header.size != dma_state.method_count &&
                     SplitResumesLater(command_list, dma_pushbuffer_subindex + 1));
                if (park_call) {
                    if (!park_split_methods) {
                        static std::atomic<u32> reported{};
                        if (reported.fetch_add(1) < 8) {
                            LOG_INFO(HW_GPU,
                                     "Split method {:#x} ({} left) on ch {}: entry {:#x}+{} is a "
                                     "call, the method resumes at {:#x}",
                                     dma_state.method, dma_state.method_count,
                                     channel_state.bind_id, u64{header.addr}, u64{header.size},
                                     split_method_end);
                        }
                    }
                    ResolveSplitMethod(header.addr, true);
                } else if (!parked_methods.empty()) {
                    ResolveSplitMethod(header.addr, false);
                }
            }
            if (dma_pushbuffer_subindex < command_list.submit_hashes.size()) {
                CheckSubmitHash(header, command_list.submit_hashes[dma_pushbuffer_subindex]);
            }
        }
        const bool use_safe = !VideoCommon::GpuSplit::Get().Active() &&
                              (Settings::IsDMALevelDefault() ? Settings::IsGPULevelHigh() : Settings::IsDMALevelSafe());
        bool gpu_written = !skip_record_read &&
            (front_lean
                 ? IsGpuWrittenCommandsFront(dma_state.dma_get, size_t{header.size} * sizeof(u32))
                 : IsGpuWrittenCommands(dma_state.dma_get, size_t{header.size} * sizeof(u32)));
        const bool wait_entry_writers =
            (front_lean ? dispatch_program_id : system.GetApplicationProcessProgramID()) ==
            Common::GameIds::CullingArgumentsProgramId;
        if (!skip_record_read && !gpu_written && VideoCommon::GpuSplit::Get().Active() &&
            wait_entry_writers && VideoCommon::GpuSplit::Get().WaitForWriters()) {
            gpu_written = (front_lean ? IsGpuWrittenCommandsFront(dma_state.dma_get,
                                                                  size_t{header.size} * sizeof(u32))
                                      : IsGpuWrittenCommands(dma_state.dma_get,
                                                             size_t{header.size} * sizeof(u32)));
        }
        const bool submitted =
            command_resume_offset < header.size &&
            dma_pushbuffer_subindex < command_list.submitted_offsets.size() &&
            (command_list.snapshot_suspensions & 1) == 0 &&
            command_list.snapshot_suspensions == suspensions.load(std::memory_order_acquire) &&
            !(front_lean
                  ? command_list.FrontDeferredEntry(static_cast<u32>(dma_pushbuffer_subindex))
                  : std::ranges::binary_search(command_list.deferred_entries,
                                               static_cast<u32>(dma_pushbuffer_subindex))) &&
            !gpu_written &&
            !(use_safe &&
              memory_manager.IsMemoryDirty(dma_state.dma_get, header.size * sizeof(u32)));
        static const bool check_parsed_entries = VideoCommon::Nx2Perf::Verify();
        if (check_parsed_entries && !submitted &&
            dma_pushbuffer_subindex < command_list.submitted_offsets.size()) {
            enum Reason : u32 { Resumed, SuspendedCopy, SuspensionsChanged, GpuWritten, SafeDirty, Count };
            static std::array<std::atomic<u64>, Count> checked{};
            static std::array<std::atomic<u64>, Count> differing{};
            static std::atomic<u64> total_checked{};
            static constexpr std::array<const char*, Count> names{
                "resumed entry", "copied during a suspension", "suspension count changed",
                "GPU-written page", "safe read of dirty memory"};
            if (total_checked.load(std::memory_order_relaxed) < 50000) {
                const Reason reason = command_resume_offset != 0                      ? Resumed
                                      : (command_list.snapshot_suspensions & 1) != 0  ? SuspendedCopy
                                      : command_list.snapshot_suspensions !=
                                              suspensions.load(std::memory_order_acquire)
                                          ? SuspensionsChanged
                                      : gpu_written ? GpuWritten
                                                    : SafeDirty;
                std::vector<u32> live(header.size);
                memory_manager.ReadBlockUnsafe(dma_state.dma_get, live.data(),
                                               live.size() * sizeof(u32));
                const CommandHeader* const copy = command_list.submitted_words.data() +
                                                  command_list.submitted_offsets[dma_pushbuffer_subindex];
                u32 first = ~0U, words = 0;
                for (u32 i = 0; i < header.size; ++i) {
                    if (copy[i].argument != live[i]) {
                        first = std::min(first, i);
                        ++words;
                    }
                }
                ++checked[reason];
                const u64 n = total_checked.fetch_add(1) + 1;
                if (words != 0) {
                    const u64 seen = differing[reason].fetch_add(1);
                    if (seen < 4) {
                        LOG_WARNING(HW_GPU,
                                    "Entry {:#x}+{:#x} parsed from memory ({}) differs from its "
                                    "submit-time copy in {} words, first at word {}",
                                    u64{header.addr}, u64{header.size}, names[reason], words, first);
                    }
                }
                if ((n % 10000) == 0) {
                    for (u32 r = 0; r < Count; ++r) {
                        LOG_INFO(HW_GPU, "Entries parsed from memory ({}): {} checked, {} differ from the submit-time copy",
                                 names[r], checked[r].load(), differing[r].load());
                    }
                }
            }
        }
        if (submitted) {
            const std::span<const CommandHeader> commands{
                command_list.submitted_words.data() +
                    command_list.submitted_offsets[dma_pushbuffer_subindex],
                header.size};
            if (command_resume_offset == 0) {
                RecordParsedEntry(header, commands);
            }
            command_resume_offset +=
                ProcessCommands(commands.subspan(command_resume_offset), command_resume_offset, true);
        } else if (use_safe) {
            Tegra::Memory::GpuGuestMemory<Tegra::CommandHeader, Tegra::Memory::GuestMemoryFlags::SafeRead>headers(memory_manager, dma_state.dma_get, header.size, &command_headers);
            const std::span<const CommandHeader> commands{headers.data(), headers.size()};
            RecordParsedEntry(header, commands);
            command_resume_offset +=
                ProcessCommands(commands.subspan(command_resume_offset), command_resume_offset);
        } else if (skip_record_read) {
            Tegra::Memory::GpuGuestMemory<Tegra::CommandHeader, Tegra::Memory::GuestMemoryFlags::UnsafeRead>headers(memory_manager, dma_state.dma_get, header.size, &command_headers);
            const std::span<const CommandHeader> commands{headers.data(), headers.size()};
            RecordParsedEntry(header, commands);
            command_resume_offset +=
                ProcessCommands(commands.subspan(command_resume_offset), command_resume_offset);
        } else if (ReadGpuWrittenCommands(dma_state.dma_get, static_cast<u32>(header.size))) {
            const std::span<const CommandHeader> commands{command_headers.data(), header.size};
            RecordParsedEntry(header, commands);
            command_resume_offset +=
                ProcessCommands(commands.subspan(command_resume_offset), command_resume_offset);
        } else {
            FlushGpuWrittenCommands(dma_state.dma_get, size_t{header.size} * sizeof(u32));
            Tegra::Memory::GpuGuestMemory<Tegra::CommandHeader, Tegra::Memory::GuestMemoryFlags::UnsafeRead>headers(memory_manager, dma_state.dma_get, header.size, &command_headers);
            const std::span<const CommandHeader> commands{headers.data(), headers.size()};
            RecordParsedEntry(header, commands);
            command_resume_offset +=
                ProcessCommands(commands.subspan(command_resume_offset), command_resume_offset);
        }
        if (puller.HasPendingAcquire()) {
            return false;
        }
        command_resume_offset = 0;
        if (dma_state.method_count != 0) {
            split_method_end = header.addr + header.size * sizeof(u32);
        }
    }

    if (++dma_pushbuffer_subindex >= command_list_size) {
        for (const auto& parked : parked_methods) {
            static std::atomic<u32> reported{};
            if (reported.fetch_add(1) < 16) {
                LOG_WARNING(HW_GPU,
                            "Submission ended with parked method {:#x} (sub {}, {} words left, "
                            "resume {:#x})",
                            parked.method, parked.subchannel, parked.method_count,
                            parked.resume_address);
            }
        }
        parked_methods.clear();
        dma_pushbuffer.pop_front();
        dma_pushbuffer_subindex = 0;
    } else {
        signal_sync = command_list.command_lists[dma_pushbuffer_subindex].sync && Settings::values.sync_memory_operations.GetValue();
    }

    if (signal_sync) {
        VideoCommon::GpuSplit::Get().Run([this] {
            rasterizer->SignalFence([this]() {
                std::scoped_lock lk(sync_mutex);
                synced = true;
                sync_cv.notify_all();
            });
        }, VideoCommon::DrainSite::GpSyncFence, VideoCommon::GpuSplit::FastDrawNeutral);
    }

    return true;
}

static const u32 g_semaphore_watch = [] {
    const char* value = std::getenv("EDEN_NX2_SEM_WATCH");
    return value ? static_cast<u32>(std::strtoull(value, nullptr, 16)) : 0U;
}();

static const bool g_record_parsed_entries = std::getenv("EDEN_NX2_PB_CHECK") != nullptr;

size_t DmaPusher::ProcessCommandsFront(std::span<const CommandHeader> commands,
                                      size_t word_offset, bool owned_words) {
    auto& split = VideoCommon::GpuSplit::Get();
    u32 cached_subchannel = max_subchannels;
    Engines::Maxwell3D* cached_3d = nullptr;
    const auto front_3d = [&]() -> Engines::Maxwell3D* {
        if (dma_state.method < non_puller_methods) {
            return nullptr;
        }
        if (cached_subchannel != dma_state.subchannel) {
            cached_subchannel = dma_state.subchannel;
            cached_3d = nullptr;
            auto* const engine = subchannels[cached_subchannel];
            if (engine != nullptr &&
                subchannel_type[cached_subchannel] == Engines::EngineTypes::Maxwell3D) {
                auto* const maxwell3d = static_cast<Engines::Maxwell3D*>(engine);
                if (maxwell3d->GetNativeMacroEngine().native_turing) {
                    cached_3d = maxwell3d;
                }
            }
        }
        return cached_3d;
    };

    size_t index = 0;
    while (index < commands.size()) {
        if (dma_state.method_count == 0) {
            const u32 header = commands[index++].argument;
            const auto mode = static_cast<SubmissionMode>(header >> 29);
            switch (mode) {
            case SubmissionMode::Increasing:
            case SubmissionMode::NonIncreasing:
            case SubmissionMode::IncreaseOnce:
                dma_state.method = header & 0x1fff;
                dma_state.subchannel = (header >> 13) & 7;
                dma_state.method_count = (header >> 16) & 0x1fff;
                dma_state.non_incrementing = mode == SubmissionMode::NonIncreasing;
                dma_increment_once = mode == SubmissionMode::IncreaseOnce;
                break;
            case SubmissionMode::Inline:
                dma_state.method = header & 0x1fff;
                dma_state.subchannel = (header >> 13) & 7;
                dma_state.dma_word_offset = u64(-s64(dma_state.dma_get));
                if (auto* const maxwell3d = front_3d()) {
                    maxwell3d->FrontCallMethod(system, split, dma_state.method,
                                              (header >> 16) & 0x1fff,
                                              dma_state.is_last_call);
                } else {
                    CallMethod((header >> 16) & 0x1fff);
                    cached_subchannel = max_subchannels;
                }
                dma_state.non_incrementing = true;
                dma_increment_once = false;
                if (puller.HasPendingAcquire()) {
                    return index;
                }
                continue;
            default:
                continue;
            }
            if (dma_state.method_count == 0 || index == commands.size()) {
                continue;
            }
        }

        const u32 pending = dma_state.method_count;
        u32 count = static_cast<u32>(std::min<size_t>(pending, commands.size() - index));
        const u32 method = dma_state.method;
        const u32* const words = &commands[index].argument;
        dma_state.dma_word_offset = u64((word_offset + index) * sizeof(u32));
        auto* const maxwell3d = front_3d();

        if (dma_state.non_incrementing) {
            if (maxwell3d != nullptr) {
                maxwell3d->FrontCallMultiMethod(system, split, method, words, count, pending);
            } else {
                if (method < non_puller_methods) {
                    count = 1;
                }
                CallMultiMethod(words, count);
                cached_subchannel = max_subchannels;
            }
            dma_state.method_count -= count;
            dma_state.is_last_call = true;
        } else if (maxwell3d != nullptr && method >= MacroRegistersStart) {
            if (dma_increment_once && count > 1) {
                ++dma_state.method;
                dma_state.non_incrementing = true;
                dma_state.method_count = pending - 1;
                dma_state.is_last_call = false;
                dma_state.dma_word_offset += sizeof(u32);
                maxwell3d->FrontCallMultiMethod(system, split, method, words, count, pending,
                                               owned_words);
                dma_state.method_count = pending - count;
                dma_state.is_last_call = true;
            } else if (dma_increment_once) {
                dma_state.is_last_call = pending <= 1;
                maxwell3d->FrontCallMethod(system, split, method, words[0],
                                          dma_state.is_last_call);
                ++dma_state.method;
                dma_state.non_incrementing = true;
                --dma_state.method_count;
            } else {
                dma_state.is_last_call = count == pending;
                dma_state.dma_word_offset += u64{count - 1} * sizeof(u32);
                dma_state.method = method + count - 1;
                dma_state.method_count = pending - count + 1;
                maxwell3d->FrontCallMultiMethod(system, split, method, words, count, pending,
                                               owned_words);
                dma_state.method = method + count;
                dma_state.method_count = pending - count;
            }
        } else if (maxwell3d != nullptr && !dma_increment_once) {
            count = std::min(count, MacroRegistersStart - method);
            maxwell3d->FrontCallMethodRun(system, split, method, words, count, true, pending);
            dma_state.dma_word_offset += u64{count - 1} * sizeof(u32);
            dma_state.is_last_call = count == pending;
            dma_state.method += count;
            dma_state.method_count -= count;
        } else {
            count = 1;
            dma_state.is_last_call = pending <= 1;
            if (maxwell3d != nullptr) {
                maxwell3d->FrontCallMethod(system, split, method, words[0],
                                          dma_state.is_last_call);
            } else {
                CallMethod(words[0]);
                cached_subchannel = max_subchannels;
            }
            ++dma_state.method;
            dma_state.non_incrementing |= dma_increment_once;
            --dma_state.method_count;
        }
        index += count;
        if (maxwell3d == nullptr && puller.HasPendingAcquire()) {
            return index;
        }
    }
    return index;
}

size_t DmaPusher::ProcessCommands(std::span<const CommandHeader> commands, size_t word_offset,
                                  bool owned_words) {
    if (g_semaphore_watch == 0 &&
        g_nx2_ampere.load(std::memory_order_relaxed) &&
        VideoCommon::GpuSplit::Get().Active() && VideoCommon::GpuSplit::Get().FrontMacros() &&
        VideoCommon::Nx2Perf::On(VideoCommon::Nx2Perf::Opt::FrontRun) &&
        !VideoCommon::Nx2Perf::Verify() && !puller.HasPendingAcquire()) {
        return ProcessCommandsFront(commands, word_offset, owned_words);
    }
    for (size_t index = 0; index < commands.size();) {
        if (dma_state.method_count && dma_state.non_incrementing) {
            auto const& command_header = commands[index];
            dma_state.dma_word_offset = u64((word_offset + index) * sizeof(u32));
            u32 max_write = u32(std::min<std::size_t>(index + dma_state.method_count, commands.size()) - index);
            if (g_nx2_ampere && dma_state.method < non_puller_methods) {
                max_write = 1;
            }
            CallMultiMethod(&command_header.argument, max_write);
            dma_state.method_count -= max_write;
            dma_state.is_last_call = true;
            index += max_write;
        } else if (dma_state.method_count) {
            if (!dma_state.non_incrementing && !dma_increment_once &&
                dma_state.method >= non_puller_methods && dma_state.method_count > 1 &&
                g_semaphore_watch == 0 && FrontRun(commands, word_offset, index)) {
                if (puller.HasPendingAcquire()) {
                    return index;
                }
                continue;
            }
            if (!dma_state.non_incrementing && !dma_increment_once &&
                dma_state.method >= non_puller_methods &&
                !VideoCommon::GpuSplit::Get().Active() &&
                g_semaphore_watch == 0) {
                auto subchannel = subchannels[dma_state.subchannel];
                if (subchannel != nullptr) {
                    const size_t available = std::min<size_t>(dma_state.method_count, commands.size() - index);
                    u32 batch_count = 0;
                    while (batch_count < available &&
                           (dma_state.method + batch_count) < subchannel->execution_mask.size() &&
                           !subchannel->execution_mask[dma_state.method + batch_count]) {
                        ++batch_count;
                    }
                    if (batch_count > 1) {
                        subchannel->method_sink.reserve(subchannel->method_sink.size() + batch_count);
                        for (u32 i = 0; i < batch_count; ++i) {
                            subchannel->method_sink.emplace_back(dma_state.method + i, commands[index + i].argument);
                        }
                        dma_state.method += batch_count;
                        dma_state.method_count -= batch_count;
                        index += batch_count;
                        continue;
                    }
                }
            }

            auto const command_header = commands[index];
            dma_state.dma_word_offset = u64((word_offset + index) * sizeof(u32));
            dma_state.is_last_call = dma_state.method_count <= 1;
            CallMethod(command_header.argument);
            dma_state.method += !dma_state.non_incrementing ? 1 : 0;
            dma_state.non_incrementing |= dma_increment_once;
            dma_state.method_count--;
            index++;
        } else {
            auto const command_header = commands[index];
            switch (command_header.mode) {
            case SubmissionMode::Increasing:
                SetState(command_header);
                dma_state.non_incrementing = false;
                dma_increment_once = false;
                break;
            case SubmissionMode::NonIncreasing:
                SetState(command_header);
                dma_state.non_incrementing = true;
                dma_increment_once = false;
                break;
            case SubmissionMode::Inline:
                dma_state.method = command_header.method;
                dma_state.subchannel = command_header.subchannel;
                dma_state.dma_word_offset = u64(-s64(dma_state.dma_get));
                CallMethod(command_header.arg_count);
                dma_state.non_incrementing = true;
                dma_increment_once = false;
                break;
            case SubmissionMode::IncreaseOnce:
                SetState(command_header);
                dma_state.non_incrementing = false;
                dma_increment_once = true;
                break;
            default:
                break;
            }
            index++;
        }
        if (puller.HasPendingAcquire()) {
            return index;
        }
    }
    return commands.size();
}

bool DmaPusher::FrontRun(std::span<const CommandHeader> commands, size_t word_offset,
                         size_t& index) {
    if (!VideoCommon::Nx2Perf::On(VideoCommon::Nx2Perf::Opt::FrontRun)) {
        return false;
    }
    auto& split = VideoCommon::GpuSplit::Get();
    const u32 method = dma_state.method;
    const u32 count = dma_state.method_count;
    if (!split.Active() || !split.FrontMacros() || count > commands.size() - index ||
        method + count > MacroRegistersStart || puller.HasPendingAcquire() ||
        subchannel_type[dma_state.subchannel] != Engines::EngineTypes::Maxwell3D) {
        return false;
    }
    auto* const subchannel = subchannels[dma_state.subchannel];
    if (subchannel == nullptr) {
        return false;
    }
    auto* const maxwell3d = static_cast<Engines::Maxwell3D*>(subchannel);
    if (!maxwell3d->GetNativeMacroEngine().native_turing) {
        return false;
    }
    if (VideoCommon::Nx2Perf::Verify()) [[unlikely]] {
        VerifyFrontRun(*maxwell3d, commands, word_offset, index);
        return true;
    }
    maxwell3d->FrontCallMethodRun(system, split, method, &commands[index].argument, count, true,
                                  count);
    dma_state.dma_word_offset = u64((word_offset + index + count - 1) * sizeof(u32));
    dma_state.is_last_call = true;
    dma_state.method = method + count;
    dma_state.method_count = 0;
    index += count;
    return true;
}

void DmaPusher::VerifyFrontRun(Engines::Maxwell3D& maxwell3d,
                               std::span<const CommandHeader> commands, size_t word_offset,
                               size_t& index) {
    const u32 method = dma_state.method;
    const u32 count = dma_state.method_count;
    const size_t start = index;
    thread_local std::vector<std::array<u32, 3>> expected;
    thread_local std::vector<std::array<u32, 3>> recorded;
    expected.clear();
    recorded.clear();
    for (u32 i = 0; i < count; ++i) {
        expected.push_back({method + i, commands[start + i].argument, count - i <= 1 ? 1U : 0U});
    }
    maxwell3d.front_run_record = &recorded;
    bool acquire = false;
    for (u32 i = 0; i < count; ++i) {
        const auto command_header = commands[index];
        dma_state.dma_word_offset = u64((word_offset + index) * sizeof(u32));
        dma_state.is_last_call = dma_state.method_count <= 1;
        CallMethod(command_header.argument);
        dma_state.method += !dma_state.non_incrementing ? 1 : 0;
        dma_state.non_incrementing |= dma_increment_once;
        dma_state.method_count--;
        index++;
        if (puller.HasPendingAcquire()) {
            acquire = true;
            break;
        }
    }
    maxwell3d.front_run_record = nullptr;
    const bool state_ok = dma_state.method == method + count && dma_state.method_count == 0 &&
                          dma_state.is_last_call && !dma_state.non_incrementing &&
                          index == start + count &&
                          dma_state.dma_word_offset ==
                              u64((word_offset + start + count - 1) * sizeof(u32));
    if (acquire || !state_ok || recorded != expected) {
        static std::atomic<u32> reports{};
        if (reports.fetch_add(1, std::memory_order_relaxed) < 64) {
            size_t first = 0;
            while (first < recorded.size() && first < expected.size() &&
                   recorded[first] == expected[first]) {
                ++first;
            }
            LOG_ERROR(HW_GPU,
                      "Nx2Perf front: run method {:#x} count {}: {} of {} writes as expected "
                      "(first difference at {}), state {}, acquire mid-run {}",
                      method, count, recorded.size(), expected.size(), first,
                      state_ok ? "same" : "differs", acquire);
        }
    }
}

void DmaPusher::ResolveSplitMethod(GPUVAddr entry_address, bool park) {
    const auto continued = std::ranges::find(parked_methods, entry_address,
                                             &ParkedMethod::resume_address);
    std::optional<ParkedMethod> resume;
    if (continued != parked_methods.end()) {
        resume = *continued;
        parked_methods.erase(continued);
    }
    if (park && dma_state.method_count != 0 && entry_address != split_method_end) {
        if (parked_methods.size() == MaxParkedMethods) {
            static std::atomic<u32> reported{};
            if (reported.fetch_add(1) < 8) {
                const auto& oldest = parked_methods.front();
                LOG_WARNING(HW_GPU,
                            "Dropping parked method {:#x} (sub {}, {} words left, resume {:#x})",
                            oldest.method, oldest.subchannel, oldest.method_count,
                            oldest.resume_address);
            }
            parked_methods.erase(parked_methods.begin());
        }
        parked_methods.push_back(ParkedMethod{
            .method = dma_state.method,
            .subchannel = dma_state.subchannel,
            .method_count = dma_state.method_count,
            .non_incrementing = dma_state.non_incrementing,
            .increment_once = dma_increment_once,
            .resume_address = split_method_end,
        });
        dma_state.method_count = 0;
        dma_increment_once = false;
    }
    if (resume && dma_state.method_count == 0) {
        dma_state.method = resume->method;
        dma_state.subchannel = resume->subchannel;
        dma_state.method_count = resume->method_count;
        dma_state.non_incrementing = resume->non_incrementing;
        dma_increment_once = resume->increment_once;
    }
}

bool DmaPusher::SplitResumesLater(const CommandList& list, size_t from) const {
    for (size_t i = from; i < list.command_lists.size(); ++i) {
        if (list.command_lists[i].size > 0 && list.command_lists[i].addr == split_method_end) {
            return true;
        }
    }
    return false;
}

void DmaPusher::SetState(const CommandHeader& command_header) {
    dma_state.method = command_header.method;
    dma_state.subchannel = command_header.subchannel;
    dma_state.method_count = command_header.method_count;
}

void DmaPusher::WatchArgument(u32 method, u32 argument) const {
    const u32 watch = g_semaphore_watch;
    if ((argument & ~0xfU) == watch) {
        LOG_INFO(HW_GPU, "Semaphore watch: channel {} subchannel {} method {:#x} argument {:#x}",
                 channel_state.bind_id, dma_state.subchannel, method, argument);
    }
}

bool DmaPusher::WantsSegment() const {
    const auto engine = subchannel_type[dma_state.subchannel];
    return (engine == Engines::EngineTypes::KeplerCompute &&
            (dma_state.method == ComputeInline || dma_state.method >= MacroRegistersStart)) ||
           (engine == Engines::EngineTypes::Maxwell3D && dma_state.method >= MacroRegistersStart);
}

void DmaPusher::CallMethod(u32 argument) {
    if (g_semaphore_watch != 0) [[unlikely]] {
        WatchArgument(dma_state.method, argument);
    }
    auto& split = VideoCommon::GpuSplit::Get();
    if (dma_state.method < non_puller_methods) {
        puller.CallPullerMethod(*this, Engines::Puller::MethodCall{
            dma_state.method,
            argument,
            dma_state.subchannel,
            dma_state.method_count,
        });
    } else {
        auto subchannel = subchannels[dma_state.subchannel];
        if (subchannel == nullptr) {
            ReportUnboundSubchannel();
            return;
        }
        if (auto& split = VideoCommon::GpuSplit::Get();
            split.Active() && split.FrontMacros() &&
            subchannel_type[dma_state.subchannel] == Engines::EngineTypes::Maxwell3D) {
            auto* const maxwell3d = static_cast<Engines::Maxwell3D*>(subchannel);
            if (maxwell3d->GetNativeMacroEngine().native_turing) {
                maxwell3d->FrontCallMethod(system, split, dma_state.method, argument,
                                           dma_state.is_last_call);
                return;
            }
        }
        const auto engine_type = subchannel_type[dma_state.subchannel];
        const bool writer = IsMemoryWriter(*subchannel, engine_type, dma_state.method);
        const auto effect = engine_type == Engines::EngineTypes::MaxwellDMA ||
                                    engine_type == Engines::EngineTypes::Fermi2D
                                ? VideoCommon::GpuSplit::Effect::Gpu
                                : VideoCommon::GpuSplit::Effect::Unknown;
        SCOPE_EXIT {
            if (writer) {
                split.NoteWriter();
            }
        };
        if (split.Active()) {
            const GPUVAddr segment = dma_state.dma_get + dma_state.dma_word_offset;
            const GPUVAddr* const opt_segment = WantsSegment() ? &segment : nullptr;
            if (split.FrontMacros()) {
                const auto type = subchannel_type[dma_state.subchannel];
                if (type == Engines::EngineTypes::Maxwell3D) {
                    auto* const maxwell3d = static_cast<Engines::Maxwell3D*>(subchannel);
                    if (maxwell3d->GetNativeMacroEngine().native_turing) {
                        maxwell3d->FrontCallMethod(system, split, dma_state.method, argument,
                                                   dma_state.is_last_call);
                        return;
                    }
                } else if (type == Engines::EngineTypes::KeplerCompute) {
                    auto* const compute = static_cast<Engines::KeplerCompute*>(subchannel);
                    if (compute->FrontRunsMacros()) {
                        compute->FrontCallMethod(system, split, dma_state.method, argument,
                                                 dma_state.is_last_call, opt_segment);
                        return;
                    }
                }
            }
            split.Method(subchannel, dma_state.method, argument, dma_state.is_last_call,
                         opt_segment, effect);
            return;
        }
        if (!subchannel->execution_mask[dma_state.method]) {
            subchannel->method_sink.emplace_back(dma_state.method, argument);
        } else {
            VideoCommon::Nx2Profile::Scope method_scope{VideoCommon::Nx2Profile::Zone::Method};
            subchannel->ConsumeSink(system);
            subchannel->current_dma_segment = dma_state.dma_get + dma_state.dma_word_offset;
            subchannel->CallMethod(system, dma_state.method, argument, dma_state.is_last_call);
        }
    }
}

void DmaPusher::CallMultiMethod(const u32* base_start, u32 num_methods) {
    if (g_semaphore_watch != 0) [[unlikely]] {
        for (u32 i = 0; i < num_methods; ++i) {
            WatchArgument(dma_state.method + (dma_state.non_incrementing ? 0 : i), base_start[i]);
        }
    }
    auto& split = VideoCommon::GpuSplit::Get();
    if (dma_state.method < non_puller_methods) {
        puller.CallMultiMethod(*this, dma_state.method, dma_state.subchannel, base_start, num_methods, dma_state.method_count);
    } else {
        auto subchannel = subchannels[dma_state.subchannel];
        if (subchannel == nullptr) {
            ReportUnboundSubchannel();
            return;
        }
        if (auto& split = VideoCommon::GpuSplit::Get();
            split.Active() && split.FrontMacros() &&
            subchannel_type[dma_state.subchannel] == Engines::EngineTypes::Maxwell3D) {
            auto* const maxwell3d = static_cast<Engines::Maxwell3D*>(subchannel);
            if (maxwell3d->GetNativeMacroEngine().native_turing) {
                maxwell3d->FrontCallMultiMethod(system, split, dma_state.method, base_start,
                                                num_methods, dma_state.method_count);
                return;
            }
        }
        const auto engine_type = subchannel_type[dma_state.subchannel];
        const bool writer = IsMemoryWriter(*subchannel, engine_type, dma_state.method);
        const auto effect = engine_type == Engines::EngineTypes::MaxwellDMA ||
                                    engine_type == Engines::EngineTypes::Fermi2D
                                ? VideoCommon::GpuSplit::Effect::Gpu
                                : VideoCommon::GpuSplit::Effect::Unknown;
        SCOPE_EXIT {
            if (writer) {
                split.NoteWriter();
            }
        };
        if (split.Active()) {
            const GPUVAddr segment = dma_state.dma_get + dma_state.dma_word_offset;
            const GPUVAddr* const opt_segment = WantsSegment() ? &segment : nullptr;
            if (split.FrontMacros()) {
                const auto type = subchannel_type[dma_state.subchannel];
                if (type == Engines::EngineTypes::Maxwell3D) {
                    auto* const maxwell3d = static_cast<Engines::Maxwell3D*>(subchannel);
                    if (maxwell3d->GetNativeMacroEngine().native_turing) {
                        maxwell3d->FrontCallMultiMethod(system, split, dma_state.method, base_start,
                                                        num_methods, dma_state.method_count);
                        return;
                    }
                } else if (type == Engines::EngineTypes::KeplerCompute) {
                    auto* const compute = static_cast<Engines::KeplerCompute*>(subchannel);
                    if (compute->FrontRunsMacros()) {
                        compute->FrontCallMultiMethod(system, split, dma_state.method, base_start,
                                                      num_methods, dma_state.method_count, opt_segment);
                        return;
                    }
                }
            }
            split.MultiMethod(subchannel, dma_state.method, base_start, num_methods,
                              dma_state.method_count, opt_segment, effect);
            return;
        }
        VideoCommon::Nx2Profile::Scope method_scope{VideoCommon::Nx2Profile::Zone::Method};
        subchannel->ConsumeSink(system);
        subchannel->current_dma_segment = dma_state.dma_get + dma_state.dma_word_offset;
        subchannel->CallMultiMethod(system, dma_state.method, base_start, num_methods, dma_state.method_count);
    }
}

void DmaPusher::RefreshSnapshot(CommandList& list, u64 now, size_t first_entry) {
    list.snapshot_suspensions = now;
    const size_t count = (std::min)(list.command_lists.size(), list.submitted_offsets.size());
    for (size_t i = first_entry; i < count; ++i) {
        const CommandListHeader& entry = list.command_lists[i];
        const u32 offset = list.submitted_offsets[i];
        if (offset + entry.size > list.submitted_words.size()) {
            continue;
        }
        memory_manager.ReadBlockUnsafe(entry.addr, list.submitted_words.data() + offset,
                                       entry.size * sizeof(u32));
    }
    list.deferred_entries.clear();
    list.front_deferred_cursor = 0;
    list.front_deferred_index = 0;
}

void DmaPusher::RefreshDeferredEntries(CommandList& list) {
    for (const u32 i : list.deferred_entries) {
        if (i >= list.command_lists.size() || i >= list.submitted_offsets.size()) {
            continue;
        }
        const CommandListHeader& entry = list.command_lists[i];
        const u32 offset = list.submitted_offsets[i];
        if (offset + entry.size > list.submitted_words.size()) {
            continue;
        }
        memory_manager.ReadBlockUnsafe(entry.addr, list.submitted_words.data() + offset,
                                       entry.size * sizeof(u32));
    }
    list.deferred_entries.clear();
    list.front_deferred_cursor = 0;
    list.front_deferred_index = 0;
}

bool DmaPusher::IsGpuWrittenCommandsFront(GPUVAddr address, size_t size) {
    if (!Tegra::g_nx2_ampere.load(std::memory_order_relaxed) || size == 0) {
        return false;
    }
    const u64 serial = memory_manager.GetMapSerial();
    for (GPUVAddr page = address & ~GPUVAddr{0xfff}; page < address + size; page += 0x1000) {
        if (page != written_gpu_page || serial != written_map_serial) {
            written_device_page = memory_manager.GpuToCpuAddress(page);
            written_gpu_page = page;
            written_map_serial = serial;
        }
        if (written_device_page && Tegra::Nx2IsGpuWritten(*written_device_page)) {
            return true;
        }
    }
    return false;
}

bool DmaPusher::IsGpuWrittenCommands(GPUVAddr address, size_t size) {
    if (!Tegra::g_nx2_ampere.load(std::memory_order_relaxed) || size == 0) {
        return false;
    }
    for (GPUVAddr page = address & ~GPUVAddr{0xfff}; page < address + size; page += 0x1000) {
        if (const auto device = memory_manager.GpuToCpuAddress(page);
            device && Tegra::Nx2IsGpuWritten(*device)) {
            return true;
        }
    }
    return false;
}

bool DmaPusher::ReadGpuWrittenCommands(GPUVAddr address, u32 count) {
    if (!Tegra::g_nx2_ampere.load(std::memory_order_relaxed) || count == 0 ||
        rasterizer == nullptr) {
        return false;
    }
    const GPUVAddr end = address + u64{count} * sizeof(u32);
    bool written = false;
    for (GPUVAddr page = address & ~GPUVAddr{0xfff}; page < end; page += 0x1000) {
        if (const auto device = memory_manager.GpuToCpuAddress(page);
            device && Tegra::Nx2IsGpuWritten(*device)) {
            Tegra::Nx2MarkCommandListPage(*device);
            written = true;
        }
    }
    if (!written) {
        return false;
    }
    auto& split = VideoCommon::GpuSplit::Get();
    if (split.Active()) {
        split.WaitForWriters();
    }
    bool past_sync = !split.Active();
    using GpuWrittenList = VideoCore::RasterizerInterface::GpuWrittenList;
    command_headers.resize_destructive(count);
    u8* const out = reinterpret_cast<u8*>(command_headers.data());
    for (GPUVAddr chunk = address; chunk < end;) {
        const GPUVAddr chunk_end = (std::min)(end, (chunk & ~GPUVAddr{0xfff}) + 0x1000);
        const std::span<u8> part{out + (chunk - address), static_cast<size_t>(chunk_end - chunk)};
        const auto device = memory_manager.GpuToCpuAddress(chunk);
        if (!device) {
            return false;
        }
        GpuWrittenList where = GpuWrittenList::Synced;
        if (Tegra::Nx2IsGpuWritten(*device)) {
            where = rasterizer->ReadGpuWrittenCommandList(*device, part, past_sync);
            if (where == GpuWrittenList::NeedsSync) {
                split.WaitForSync();
                past_sync = true;
                where = rasterizer->ReadGpuWrittenCommandList(*device, part, true);
            }
        }
        if (where == GpuWrittenList::Unknown) {
            return false;
        }
        if (where == GpuWrittenList::Synced) {
            memory_manager.ReadBlockUnsafe(chunk, part.data(), part.size());
        }
        chunk = chunk_end;
    }
    return true;
}

void DmaPusher::FlushGpuWrittenCommands(GPUVAddr address, size_t size) {
    if (!IsGpuWrittenCommands(address, size)) {
        return;
    }
    VideoCommon::GpuSplit::Get().Drain(VideoCommon::DrainSite::ListFlush);
    const GPUVAddr first_page = address & ~GPUVAddr{0xfff};
    const GPUVAddr end_page = (address + size + 0xfff) & ~GPUVAddr{0xfff};
    if (memory_manager.IsMemoryDirty(first_page, end_page - first_page,
                                     VideoCommon::CacheType::BufferCache)) {
        VideoCommon::GpuSplit::Get().Run(
            [memory = &memory_manager, first_page, size = end_page - first_page] {
                memory->FlushRegion(first_page, size, VideoCommon::CacheType::BufferCache);
            },
            VideoCommon::DrainSite::ListFlush, VideoCommon::GpuSplit::FastDrawNeutral);
    }
    if (rasterizer == nullptr) {
        return;
    }
    for (GPUVAddr page = first_page; page < end_page; page += 0x1000) {
        if (const auto device = memory_manager.GpuToCpuAddress(page);
            device && Tegra::Nx2IsCommandListPage(*device)) {
            rasterizer->NoteGpuWrittenCommandListSynced(*device);
        }
    }
}

void DmaPusher::ReportUnboundSubchannel() {
    static std::atomic<u32> reported{};
    if (reported.fetch_add(1) < 8) {
        LOG_WARNING(HW_GPU, "Dropping method {:#x} on unbound subchannel {}", dma_state.method,
                    dma_state.subchannel);
    }
}

void DmaPusher::CheckSubmitHash(const CommandListHeader& header, u64 submit_hash) {
    std::vector<u32> words(header.size);
    memory_manager.ReadBlockUnsafe(header.addr, words.data(), words.size() * sizeof(u32));
    static std::atomic<u64> checked{};
    static std::atomic<u64> changed{};
    ++checked;
    if (HashPushbufferWords(words) != submit_hash) {
        if (changed.fetch_add(1) < 16) {
            LOG_WARNING(HW_GPU, "pushbuffer entry {:#x}+{:#x} changed between submit and execution",
                        header.addr.Value(), header.size.Value());
        }
    }
    if ((checked % 20000) == 0) {
        LOG_WARNING(HW_GPU, "pushbuffer check: {} of {} entries changed after submit",
                    changed.load(), checked.load());
    }
}

void DmaPusher::RecordParsedEntry(const CommandListHeader& header,
                                  std::span<const CommandHeader> commands) {
    if (!g_record_parsed_entries) {
        return;
    }
    u64 hash = 0xcbf29ce484222325ULL;
    for (const CommandHeader& command : commands) {
        hash = (hash ^ command.argument) * 0x100000001b3ULL;
    }
    parsed_entries[parsed_entry_count++ % parsed_entries.size()] = {header.addr, static_cast<u32>(header.size), hash};
}

void DmaPusher::DumpCurrentEntry(const char* reason) {
    for (size_t i = 0; i < std::min(parsed_entry_count, parsed_entries.size()); ++i) {
        const auto& entry = parsed_entries[(parsed_entry_count - 1 - i) % parsed_entries.size()];
        std::vector<u32> words(entry.size);
        memory_manager.ReadBlockUnsafe(entry.address, words.data(), words.size() * sizeof(u32));
        u64 hash = 0xcbf29ce484222325ULL;
        for (const u32 word : words) {
            hash = (hash ^ word) * 0x100000001b3ULL;
        }
        LOG_WARNING(HW_GPU, "  parsed -{}: {:#x}+{:#x} {}", i, entry.address, entry.size,
                    hash == entry.hash ? "unchanged" : "CHANGED since parsed");
    }
    if (static const char* const path = std::getenv("EDEN_NX2_PB_DUMP");
        path != nullptr && !dma_pushbuffer.empty()) {
        if (std::FILE* file = std::fopen(path, "wb")) {
            const auto& lists = dma_pushbuffer.front().command_lists;
            const u64 current = dma_pushbuffer_subindex;
            const u64 count = lists.size();
            std::fwrite(&count, sizeof(count), 1, file);
            std::fwrite(&current, sizeof(current), 1, file);
            for (const CommandListHeader& header : lists) {
                const u64 address = header.addr;
                const u32 size = static_cast<u32>(header.size);
                std::vector<u32> words(size);
                memory_manager.ReadBlockUnsafe(address, words.data(), words.size() * sizeof(u32));
                std::fwrite(&address, sizeof(address), 1, file);
                std::fwrite(&size, sizeof(size), 1, file);
                std::fwrite(words.data(), sizeof(u32), words.size(), file);
            }
            std::fclose(file);
        }
    }
    LOG_WARNING(HW_GPU, "pushbuffer dump ({}): method={:#x} sub={} count={} non_inc={} get={:#x}",
                reason, dma_state.method, dma_state.subchannel, dma_state.method_count,
                dma_state.non_incrementing, dma_state.dma_get);
    if (dma_pushbuffer.empty()) {
        return;
    }
    const auto& lists = dma_pushbuffer.front().command_lists;
    const size_t first = dma_pushbuffer_subindex >= 2 ? dma_pushbuffer_subindex - 2 : 0;
    for (size_t i = first; i <= dma_pushbuffer_subindex && i < lists.size(); ++i) {
        const CommandListHeader& header = lists[i];
        LOG_WARNING(HW_GPU, "  entry {} of {}: addr={:#x} size={:#x}", i, lists.size(),
                    header.addr.Value(), header.size.Value());
        for (u64 word = 0; word < std::min<u64>(header.size, 0x80); word += 8) {
            std::string gpu_line;
            std::string cpu_line;
            for (u64 j = word; j < std::min<u64>(header.size, word + 8); ++j) {
                const GPUVAddr address = header.addr + j * sizeof(u32);
                const u32 gpu_value = memory_manager.Read<u32>(address);
                const u32 cpu_value = system.ApplicationMemory().Read32(address);
                gpu_line += fmt::format(" {:08x}", gpu_value);
                cpu_line += gpu_value == cpu_value ? std::string(" ........")
                                                   : fmt::format(" {:08x}", cpu_value);
            }
            LOG_WARNING(HW_GPU, "    +{:03x}:{}", word * 4, gpu_line);
            LOG_WARNING(HW_GPU, "    cpu :{}", cpu_line);
        }
    }
}

void DmaPusher::BindRasterizer(VideoCore::RasterizerInterface* rasterizer_) {
    rasterizer = rasterizer_;
}

}
