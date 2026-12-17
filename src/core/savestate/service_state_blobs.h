// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>

#include <string_view>
#include <vector>

#include "common/common_types.h"
#include <string>
#include <vector>

#include "common/savestate/archive.h"

// Formats of the per-handler state blobs that SessionRequestHandler::CaptureSaveState writes
// (section SVST). Shared by the services and the loader, so a blob can be checked in Validate
// before the handler it belongs to has been recreated.
namespace Core::SaveState::ServiceBlobs {

enum Kind : u32 {
    KindNx2Vi2 = 1,
    KindNx2Gpu = 2,
    KindNx2Syncpt = 3,
    KindAudioOut = 4,
    KindNx2Gsv = 5,
    KindAudioDevice = 6,
    KindNx2Video = 7,
    KindAudioRenderer = 8,
};

/// IAudioOut: AudioCore::AudioOut::System::CaptureSaveState after a version word.
inline constexpr u32 AudioOutVersion = 4; ///< v3 adds device volume; v4 adds buffer event signal

/// IAudioDevice: whether its events are signalled. A new IAudioDevice signals its device event,
/// and a game that cleared it long ago reads that as an output device change.
struct AudioDeviceState {
    static constexpr u32 Version = 2;

    u32 version = Version;
    u8 event_signaled = 0;
    u8 notification_signaled = 0;
    f32 device_volume = 1.0f; ///< v2: SetAudioDeviceOutputVolume("AudioTvOutput")

    bool Serialize(Common::SaveState::Archive& ar) {
        ar.Do(version);
        if (ar.IsReading() && (version < 1 || version > Version)) {
            ar.Fail("unknown IAudioDevice state version");
            return false;
        }
        ar.Do(event_signaled);
        ar.Do(notification_signaled);
        if (version >= 2) {
            ar.Do(device_volume);
        }
        return ar.Ok();
    }
};

/// IAudioRenderer: whether it runs, its two settings and (v2) the voices' server-side state as
/// bytes (wave buffer bookkeeping and playback positions; the game counts released wave buffers
/// against it). Mixes, effects, sinks and channel resources are not saved: the game sends them
/// with every RequestUpdate. Pools it attached long ago are adopted from their Attached state.
/// Effect delay lines and similar DSP history start empty.
struct AudioRendererState {
    static constexpr u32 Version = 3; ///< 2: voices; 3: splitters and in-use mixes

    u32 version = Version;
    u8 active = 0;
    u8 reserved[3]{};
    u32 rendering_time_limit = 100;
    f32 voice_drop = 1.0f;
    // v2
    u64 pool_base = 0;
    u32 pool_count = 0;
    u32 voice_count = 0;
    u32 info_size = 0;
    u32 state_size = 0;
    std::vector<u8> infos;
    std::vector<u8> cpu_states;
    std::vector<u8> dsp_states;
    // v3
    std::vector<u8> routing; ///< AudioCore::Renderer::System::CaptureRoutingForSaveState

    bool Serialize(Common::SaveState::Archive& ar) {
        ar.Do(version);
        if (ar.IsReading() && (version < 1 || version > Version)) {
            ar.Fail("unknown IAudioRenderer state version");
            return false;
        }
        ar.Do(active);
        ar.Do(rendering_time_limit);
        ar.Do(voice_drop);
        if (version >= 2) {
            ar.Do(pool_base);
            ar.Do(pool_count);
            ar.Do(voice_count);
            ar.Do(info_size);
            ar.Do(state_size);
            ar.Do(infos);
            ar.Do(cpu_states);
            ar.Do(dsp_states);
        }
        if (version >= 3) {
            ar.Do(routing);
        }
        return ar.Ok();
    }
};

/// INx2VideoSession (nx2:vdecsvc): the client-visible bookkeeping of a video decoder session.
/// The host decoder itself isn't saved: after a load it starts again at the next keyframe
/// (inputs before it are dropped), and frames decoded but not yet in an image are lost.
struct Nx2VideoState {
    static constexpr u32 Version = 2;

    struct Input {
        std::vector<u8> data;
        u64 pts = 0;
        u8 end = 0;
    };
    struct Fence {
        u32 image;
        u32 syncpoint;
        u32 value;
    };
    struct Output {
        u32 image;
        u32 width;
        u32 height;
        u32 end;
        u64 pts;
    };

    u32 version = Version;
    std::string codec;
    u32 width = 0;
    u32 height = 0;
    u64 movie_program_id = 0;
    u8 configured = 0; ///< Configure ran: the decode thread runs
    u8 stream_ended = 0;
    u8 has_refused = 0;
    u8 reserved = 0;
    u64 submitted = 0;
    u32 syncpoint = ~0U;
    u32 sync_base = 0;
    u32 handed = 0;
    u32 pending_ends = 0;
    u64 frames_out = 0;
    u64 frames_dropped = 0;
    u64 frame_interval = 16667;
    u64 last_decoded_pts = 0;
    std::vector<Input> inputs;
    Input refused;
    std::vector<u32> free_images;
    std::vector<u32> registered;
    std::vector<Fence> release_fences;
    std::vector<Output> outputs;
    /// v2: the decoder syncpoint's guest value (frames written to images). A same-boot load puts
    /// it back: the restored client's fences above it must not read as reached.
    u32 syncpoint_value = 0;

    static void DoInput(Common::SaveState::Archive& ar, Input& in) {
        ar.Do(in.data);
        ar.Do(in.pts);
        ar.Do(in.end);
    }

    bool Serialize(Common::SaveState::Archive& ar) {
        ar.Do(version);
        if (ar.IsReading() && (version == 0 || version > Version)) {
            ar.Fail("unknown nx2:vdecsvc state version");
            return false;
        }
        ar.Do(codec);
        ar.Do(width);
        ar.Do(height);
        ar.Do(movie_program_id);
        ar.Do(configured);
        ar.Do(stream_ended);
        ar.Do(has_refused);
        ar.Do(reserved);
        ar.Do(submitted);
        ar.Do(syncpoint);
        ar.Do(sync_base);
        ar.Do(handed);
        ar.Do(pending_ends);
        ar.Do(frames_out);
        ar.Do(frames_dropped);
        ar.Do(frame_interval);
        ar.Do(last_decoded_pts);
        u64 count = inputs.size();
        ar.Do(count);
        if (ar.IsReading()) {
            if (!ar.Ok() || count > 4096) {
                ar.Fail("nx2:vdecsvc input count is out of range");
                return false;
            }
            inputs.resize(static_cast<size_t>(count));
        }
        for (auto& in : inputs) {
            DoInput(ar, in);
        }
        DoInput(ar, refused);
        ar.Do(free_images);
        ar.Do(registered);
        ar.Do(release_fences);
        ar.Do(outputs);
        if (version >= 2) {
            ar.Do(syncpoint_value);
        }
        return ar.Ok();
    }
};

/// INx2SyncptSession: slot requests still waiting for their syncpoint value (TIPC 201).
struct Nx2SyncptState {
    static constexpr u32 Version = 1;

    struct Request {
        u32 slot;
        u32 syncpoint;
        u64 value;
    };

    u32 version = Version;
    std::vector<Request> pending;

    bool Serialize(Common::SaveState::Archive& ar) {
        ar.Do(version);
        if (ar.IsReading() && version != Version) {
            ar.Fail("unknown nx2:syncpt state version");
            return false;
        }
        ar.Do(pending);
        return ar.Ok();
    }
};

/// INx2GraphicsSystemSession: the native memory and image objects (gsv 111/114/423/429/911/315)
/// that nx2:vi2 presents and nx2:video decodes into. Plain records; no host objects behind them.
struct Nx2GsvState {
    static constexpr u32 Version = 1;

    struct Memory {
        u32 id;
        u32 reserved;
        u64 size;
        u64 address;
    };
    struct Image {
        u32 id;
        u32 memory;
        std::array<u32, 16> preference;
        u64 size;
        u64 offset;
        u32 count;
        u8 window_pool;
        u8 decoder;
        u8 gpu_read;
        u8 reserved;
    };

    u32 version = Version;
    u32 next_memory = 1;
    u32 next_image = 1;
    std::vector<Memory> memories;
    std::vector<Image> images;

    bool Serialize(Common::SaveState::Archive& ar) {
        ar.Do(version);
        if (ar.IsReading() && version != Version) {
            ar.Fail("unknown nx2:gsv state version");
            return false;
        }
        ar.Do(next_memory);
        ar.Do(next_image);
        ar.Do(memories);
        ar.Do(images);
        return ar.Ok();
    }
};

/// INx2GpuSession: GPU memory handles (sub 101) and graphics device ids (41). The GPU mappings
/// themselves are in Nx2GpuMemoryRegistry, saved by GPUS.
struct Nx2GpuState {
    static constexpr u32 Version = 3; ///< 2: sparse and GPU-only regions, tiles, video_core state
                                    ///< 3: the puller's semaphore mirror table and direct words,
                                    ///<    and the native QMD dependency table

    struct Memory {
        u32 handle;
        u32 reserved;
        u64 address;
        u64 size;
    };
    struct Region { ///< A lazily backed region (214): sparse, or GPU-only
        u64 start;
        u64 size;
        u8 gpu_only;
        u8 tiles; ///< The game maps its own memory into it (216)
        u8 warned;
        u8 reserved[5];
    };
    struct Range {
        u64 address;
        u64 size;
    };
    struct GpuOnlyTile {
        u64 address;
        u64 size;
        u64 region;
        u64 offset;
        u32 memory_handle;
        u32 reserved;
    };
    struct MemoryOwner { ///< (handle, offset) -> (end offset, region)
        u64 offset;
        u64 end;
        u64 region;
        u32 handle;
        u32 reserved;
    };
    struct SharedMemory { ///< (handle, offset) -> region
        u64 offset;
        u64 region;
        u32 handle;
        u32 reserved;
    };
    struct VideoRegion { ///< video_core's view of a sparse region (Nx2SparseRegionState)
        u64 start;
        u64 size;
        u64 block_size;
        u64 written_count;
        u64 mapped_count;
    };

    u32 version = Version;
    u32 next_memory_handle = 1;
    u64 devices = 0; ///< Bit n: graphics device id n is in use
    std::vector<Memory> memory;
    // v2
    std::vector<Region> regions;
    std::vector<u8> region_blocks;     ///< Each region's block states, one byte per block
    std::vector<u8> region_tile_pages; ///< Bits: each tiled region's 4 KiB pages a tile maps
    std::vector<Range> gpu_only_ranges;
    std::vector<GpuOnlyTile> gpu_only_tiles;
    std::vector<MemoryOwner> gpu_only_memory;
    std::vector<SharedMemory> shared_memory;
    std::vector<u64> shared_regions;
    u64 gpu_only_tile_max = 0;
    u64 gpu_only_tile_bytes = 0;
    u64 tile_bytes = 0;
    u64 alias_hint = 0;
    u64 sparse_low = ~u64{0};
    u64 sparse_high = 0;
    std::vector<VideoRegion> video_regions;
    std::vector<u8> video_bits; ///< Bits: each video region's written blocks, then mapped tiles
    // v3
    std::vector<u64> semaphore_regions; ///< video_core's mirror table, slot by slot (0 = free)
    std::vector<u64> semaphore_direct;  ///< Per slot, its first-page direct-release word bits
    struct QmdState {
        u64 address;
        std::array<u32, 64> descriptor;
        s32 dependencies;
        s32 deferred;
        u8 loaded;
        u8 scheduled;
        u8 completed;
        u8 reserved[5];
    };
    std::vector<QmdState> qmd_states; ///< video_core's native QMD dependency table

    bool Serialize(Common::SaveState::Archive& ar) {
        ar.Do(version);
        if (ar.IsReading() && (version < 1 || version > Version)) {
            ar.Fail("unknown nx2:gpu state version");
            return false;
        }
        ar.Do(next_memory_handle);
        ar.Do(devices);
        ar.Do(memory);
        if (version >= 2) {
            ar.Do(regions);
            ar.Do(region_blocks);
            ar.Do(region_tile_pages);
            ar.Do(gpu_only_ranges);
            ar.Do(gpu_only_tiles);
            ar.Do(gpu_only_memory);
            ar.Do(shared_memory);
            ar.Do(shared_regions);
            ar.Do(gpu_only_tile_max);
            ar.Do(gpu_only_tile_bytes);
            ar.Do(tile_bytes);
            ar.Do(alias_hint);
            ar.Do(sparse_low);
            ar.Do(sparse_high);
            ar.Do(video_regions);
            ar.Do(video_bits);
        }
        if (version >= 3) {
            ar.Do(semaphore_regions);
            ar.Do(semaphore_direct);
            ar.Do(qmd_states);
        }
        return ar.Ok();
    }

    /// Bit packing for the vectors above: appends `bits`, padded to a byte.
    static void PackBits(std::vector<u8>& out, const std::vector<bool>& bits) {
        const size_t base = out.size();
        out.resize(base + (bits.size() + 7) / 8);
        for (size_t i = 0; i < bits.size(); ++i) {
            if (bits[i]) {
                out[base + i / 8] |= static_cast<u8>(1U << (i % 8));
            }
        }
    }
    /// Reads `count` bits at byte `pos` (advanced past them). False if out of data.
    static bool UnpackBits(const std::vector<u8>& in, size_t& pos, size_t count,
                           std::vector<bool>& bits) {
        const size_t bytes = (count + 7) / 8;
        if (pos > in.size() || bytes > in.size() - pos) {
            return false;
        }
        bits.assign(count, false);
        for (size_t i = 0; i < count; ++i) {
            bits[i] = (in[pos + i / 8] >> (i % 8)) & 1;
        }
        pos += bytes;
        return true;
    }
};

/// INx2Vi2Session: the display release fence (QueueRelease) and present pacing state.
struct Nx2Vi2State {
    static constexpr u32 Version = 1;
    static constexpr std::string_view ReleaseEventName = "nx2:vi2 buffer release";

    u32 version = Version;
    u32 release_syncpoint = ~0U; ///< nvdrv syncpoint id, ~0 if no release fence was handed out
    u32 release_value = 0;
    s64 release_time_ns = 0;
    u32 release_queued = 0;
    u32 swap_word = 0;
    u64 presents = 0;
    u32 previous_fence_id = ~0U;
    u32 previous_fence_value = 0;
    s64 next_core_vblank_ns = 0;

    /// Returns false (with the archive failed) on a short or unknown blob.
    bool Serialize(Common::SaveState::Archive& ar) {
        ar.Do(version);
        if (ar.IsReading() && version != Version) {
            ar.Fail("unknown nx2:vi2 state version");
            return false;
        }
        ar.Do(release_syncpoint);
        ar.Do(release_value);
        ar.Do(release_time_ns);
        ar.Do(release_queued);
        ar.Do(swap_word);
        ar.Do(presents);
        ar.Do(previous_fence_id);
        ar.Do(previous_fence_value);
        ar.Do(next_core_vblank_ns);
        return ar.Ok();
    }
};

} // namespace Core::SaveState::ServiceBlobs
