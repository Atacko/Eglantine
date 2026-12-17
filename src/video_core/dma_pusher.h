// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <optional>
#include <span>
#include <vector>
#include <boost/container/small_vector.hpp>
#include <deque>
#include <queue>

#include "common/bit_field.h"
#include "common/common_types.h"
#include "common/scratch_buffer.h"
#include "video_core/engines/engine_interface.h"
#include "video_core/engines/puller.h"

namespace Core {
class System;
}

namespace Tegra {

namespace Control {
struct ChannelState;
}

namespace Engines {
class Maxwell3D;
}

class GPU;
class MemoryManager;

enum class SubmissionMode : u32 {
    IncreasingOld = 0,
    Increasing = 1,
    NonIncreasingOld = 2,
    NonIncreasing = 3,
    Inline = 4,
    IncreaseOnce = 5
};

enum class BufferMethods : u32 {
    BindObject = 0x0,
    Illegal = 0x1,
    Nop = 0x2,
    SemaphoreAddressHigh = 0x4,
    SemaphoreAddressLow = 0x5,
    SemaphoreSequencePayload = 0x6,
    SemaphoreOperation = 0x7,
    NonStallInterrupt = 0x8,
    WrcacheFlush = 0x9,
    MemOpA = 0xA,
    MemOpB = 0xB,
    MemOpC = 0xC,
    MemOpD = 0xD,
    RefCnt = 0x14,
    SemaphoreAcquire = 0x1A,
    SemaphoreRelease = 0x1B,
    SyncpointPayload = 0x1C,
    SyncpointOperation = 0x1D,
    WaitForIdle = 0x1E,
    CRCCheck = 0x1F,
    Yield = 0x20,
    NonPullerMethods = 0x40,
};

struct CommandListHeader {
    union {
        u64 raw;
        BitField<0, 40, GPUVAddr> addr;
        BitField<40, 1, u64> allow_flush;
        BitField<41, 1, u64> is_push_buffer;
        BitField<42, 21, u64> size;
        BitField<63, 1, u64> sync;
    };
};
static_assert(sizeof(CommandListHeader) == sizeof(u64), "CommandListHeader is incorrect size");

union CommandHeader {
    u32 argument;
    BitField<0, 13, u32> method;
    BitField<0, 24, u32> method_count_;
    BitField<13, 3, u32> subchannel;
    BitField<16, 13, u32> arg_count;
    BitField<16, 13, u32> method_count;
    BitField<29, 3, SubmissionMode> mode;
};
static_assert(std::is_standard_layout_v<CommandHeader>, "CommandHeader is not standard layout");
static_assert(sizeof(CommandHeader) == sizeof(u32), "CommandHeader has incorrect size!");

inline CommandHeader BuildCommandHeader(BufferMethods method, u32 arg_count, SubmissionMode mode) {
    CommandHeader result{};
    result.method.Assign(static_cast<u32>(method));
    result.arg_count.Assign(arg_count);
    result.mode.Assign(mode);
    return result;
}

struct CommandList final {
    CommandList() = default;
    explicit CommandList(std::size_t size) : command_lists(size) {}
    explicit CommandList(boost::container::small_vector<CommandHeader, 512>&& prefetch_command_list_)
        : prefetch_command_list{std::move(prefetch_command_list_)} {}

    boost::container::small_vector<CommandListHeader, 512> command_lists;
    boost::container::small_vector<CommandHeader, 512> prefetch_command_list;
    std::vector<u64> submit_hashes;
    std::vector<CommandHeader> submitted_words;
    std::vector<u32> submitted_offsets;
    std::vector<u32> deferred_entries;
    u64 snapshot_suspensions = 0;
    size_t front_deferred_cursor{};
    u32 front_deferred_index{};

    bool FrontDeferredEntry(u32 index) {
        if (index < front_deferred_index) {
            front_deferred_cursor = 0;
        }
        front_deferred_index = index;
        while (front_deferred_cursor < deferred_entries.size() &&
               deferred_entries[front_deferred_cursor] < index) {
            ++front_deferred_cursor;
        }
        return front_deferred_cursor < deferred_entries.size() &&
               deferred_entries[front_deferred_cursor] == index;
    }
};

inline u64 HashPushbufferWords(std::span<const u32> words) {
    u64 hash = 0xcbf29ce484222325ULL;
    for (const u32 word : words) {
        hash = (hash ^ word) * 0x100000001b3ULL;
    }
    return hash;
}

class DmaPusher final {
public:
    std::atomic<u64> suspensions{0};

    explicit DmaPusher(Core::System& system_, MemoryManager& memory_manager_, Control::ChannelState& channel_state_);
    ~DmaPusher();

    void Push(CommandList&& entries) {
        const u64 now = suspensions.load(std::memory_order_acquire);
        if (!entries.submitted_offsets.empty() && (now & 1) == 0) {
            if (ResnapshotEnabled() && entries.snapshot_suspensions != now) {
                RefreshSnapshot(entries, now);
            } else if (!entries.deferred_entries.empty()) {
                RefreshDeferredEntries(entries);
            }
        }
        dma_pushbuffer.push_back(std::move(entries));
    }

    void DispatchCalls();

    [[nodiscard]] bool HasPendingAcquire() const {
        return puller.HasPendingAcquire();
    }
    [[nodiscard]] bool CanResumeAcquire() {
        return puller.CanResumeAcquire(*this);
    }

    void BindSubchannel(Engines::EngineInterface* engine, u32 subchannel_id, Engines::EngineTypes engine_type) {
        subchannels[subchannel_id] = engine;
        subchannel_type[subchannel_id] = engine_type;
    }

    void BindRasterizer(VideoCore::RasterizerInterface* rasterizer);

private:
    static bool IsMemoryWriter(const Engines::EngineInterface& engine,
                               Engines::EngineTypes type, u32 method);
    static constexpr u32 non_puller_methods = 0x40;
    static constexpr u32 max_subchannels = 8;
    bool Step();
    bool IsGpuWrittenCommandsFront(GPUVAddr address, size_t size);
    bool front_lean{};
    u64 dispatch_program_id{};
    GPUVAddr written_gpu_page{~GPUVAddr{0}};
    u64 written_map_serial{~u64{0}};
    std::optional<u64> written_device_page;
    size_t ProcessCommands(std::span<const CommandHeader> commands, size_t word_offset = 0,
                           bool owned_words = false);
    size_t ProcessCommandsFront(std::span<const CommandHeader> commands, size_t word_offset,
                                bool owned_words);
    size_t command_resume_offset{};

    void SetState(const CommandHeader& command_header);

    void CallMethod(u32 argument);
    void CallMultiMethod(const u32* base_start, u32 num_methods);
    bool FrontRun(std::span<const CommandHeader> commands, size_t word_offset, size_t& index);
    void VerifyFrontRun(Engines::Maxwell3D& maxwell3d, std::span<const CommandHeader> commands,
                        size_t word_offset, size_t& index);
    [[nodiscard]] bool WantsSegment() const;
    void ReportUnboundSubchannel();
    void WatchArgument(u32 method, u32 argument) const;

public:
    void DumpCurrentEntry(const char* reason);
    void CheckSubmitHash(const CommandListHeader& header, u64 submit_hash);
    void RecordParsedEntry(const CommandListHeader& header, std::span<const CommandHeader> commands);
    bool IsGpuWrittenCommands(GPUVAddr address, size_t size);
    void RefreshSnapshot(CommandList& list, u64 now, size_t first_entry = 0);
    void RefreshDeferredEntries(CommandList& list);

    static bool ResnapshotEnabled() {
        static const bool enabled = [] {
            const char* value = std::getenv("EDEN_NX2_RESNAPSHOT");
            return value == nullptr || value[0] != '0';
        }();
        return enabled;
    }
    bool ReadGpuWrittenCommands(GPUVAddr address, u32 count);
    void FlushGpuWrittenCommands(GPUVAddr address, size_t size);

private:

public:
    Common::ScratchBuffer<CommandHeader> command_headers;

    std::deque<CommandList> dma_pushbuffer;
    std::size_t dma_pushbuffer_subindex{};

    struct DmaState {
        u32 method;
        u32 subchannel;
        u32 method_count;
        u32 length_pending;
        GPUVAddr dma_get;
        u64 dma_word_offset;
        bool non_incrementing;
        bool is_last_call;
    };

    Core::System& system;
    MemoryManager& memory_manager;
    Control::ChannelState& channel_state;

    DmaState dma_state{};

    struct ParkedMethod {
        u32 method;
        u32 subchannel;
        u32 method_count;
        bool non_incrementing;
        bool increment_once;
        GPUVAddr resume_address;
    };
    void ResolveSplitMethod(GPUVAddr entry_address, bool park);
    bool SplitResumesLater(const CommandList& list, size_t from) const;
    static constexpr size_t MaxParkedMethods = 16;

    struct ParsedEntry {
        GPUVAddr address;
        u32 size;
        u64 hash;
    };
    std::array<ParsedEntry, 64> parsed_entries{};
    size_t parsed_entry_count{};
    std::vector<ParkedMethod> parked_methods;
    GPUVAddr split_method_end{};

    std::array<Engines::EngineInterface*, max_subchannels> subchannels{};
    std::array<Engines::EngineTypes, max_subchannels> subchannel_type;

    Engines::Puller puller;
    std::mutex sync_mutex;
    std::condition_variable sync_cv;

    VideoCore::RasterizerInterface* rasterizer = nullptr;

    const bool ib_enable : 1 = true;
    bool dma_increment_once : 1 = false;
    bool signal_sync : 1 = false;
    bool synced : 1 = false;
};

}
