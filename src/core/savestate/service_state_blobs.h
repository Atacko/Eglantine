// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "common/common_types.h"

#include "common/savestate/archive.h"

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

inline constexpr u32 AudioOutVersion = 4;

struct AudioDeviceState {
    static constexpr u32 Version = 2;

    u32 version = Version;
    u8 event_signaled = 0;
    u8 notification_signaled = 0;
    f32 device_volume = 1.0f;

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

struct AudioRendererState {
    static constexpr u32 Version = 3;

    u32 version = Version;
    u8 active = 0;
    u8 reserved[3]{};
    u32 rendering_time_limit = 100;
    f32 voice_drop = 1.0f;
    u64 pool_base = 0;
    u32 pool_count = 0;
    u32 voice_count = 0;
    u32 info_size = 0;
    u32 state_size = 0;
    std::vector<u8> infos;
    std::vector<u8> cpu_states;
    std::vector<u8> dsp_states;
    std::vector<u8> routing;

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

struct Nx2VideoState {
    static constexpr u32 Version = 4;
    static constexpr size_t MaxParameterSets = 16;
    static constexpr size_t MaxParameterSetSize = 1024;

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
    u8 configured = 0;
    u8 stream_ended = 0;
    u8 has_refused = 0;
    u8 stopped = 0;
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
    u32 syncpoint_value = 0;
    std::vector<u32> completed_free;
    std::vector<std::vector<u8>> parameter_sets;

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
        ar.Do(stopped);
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
        if (!ar.IsReading() && count > 4096) {
            ar.Fail("nx2:vdecsvc input count is out of range");
            return false;
        }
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
        if (version >= 3) {
            ar.Do(completed_free);
        }
        if (version >= 4) {
            u32 sets = static_cast<u32>(parameter_sets.size());
            ar.Do(sets);
            if (!ar.Ok() || sets > MaxParameterSets) {
                ar.Fail("nx2:vdecsvc parameter set count is out of range");
                return false;
            }
            parameter_sets.resize(sets);
            for (auto& set : parameter_sets) {
                ar.Do(set);
                if (!ar.Ok() || set.empty() || set.size() > MaxParameterSetSize) {
                    ar.Fail("nx2:vdecsvc parameter set size is out of range");
                    return false;
                }
            }
        }
        return ar.Ok();
    }
};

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

    bool CheckLayout(std::string& why) const {
        if (next_memory == 0 || next_image == 0) {
            why = "native object counters must start at 1";
            return false;
        }
        std::unordered_set<u32> ids;
        for (const auto& memory : memories) {
            if (memory.id == 0 || memory.id >= next_memory || !ids.insert(memory.id).second) {
                why = "native memory " + std::to_string(memory.id) +
                      " is zero, repeated or not below next_memory " +
                      std::to_string(next_memory);
                return false;
            }
        }
        ids.clear();
        for (const auto& image : images) {
            if (image.id == 0 || image.id >= next_image || !ids.insert(image.id).second) {
                why = "native image " + std::to_string(image.id) +
                      " is zero, repeated or not below next_image " + std::to_string(next_image);
                return false;
            }
        }
        return true;
    }
};

struct Nx2GpuState {
    static constexpr u32 Version = 3;
    static constexpr u64 RegionBlockSize = 4ULL << 20;
    static constexpr u8 RegionBlockEmpty = 0;
    static constexpr u8 RegionBlockFailed = 2;
    static constexpr u8 RegionBlockWritten = 4;

    struct Limits {
        u64 page_size;
        u64 video_tile_size;
        size_t semaphore_slots;
        size_t semaphore_words;
    };

    struct Memory {
        u32 handle;
        u32 reserved;
        u64 address;
        u64 size;
    };
    struct Region {
        u64 start;
        u64 size;
        u8 gpu_only;
        u8 tiles;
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
    struct MemoryOwner {
        u64 offset;
        u64 end;
        u64 region;
        u32 handle;
        u32 reserved;
    };
    struct SharedMemory {
        u64 offset;
        u64 region;
        u32 handle;
        u32 reserved;
    };
    struct VideoRegion {
        u64 start;
        u64 size;
        u64 block_size;
        u64 written_count;
        u64 mapped_count;
    };

    u32 version = Version;
    u32 next_memory_handle = 1;
    u64 devices = 0;
    std::vector<Memory> memory;
    std::vector<Region> regions;
    std::vector<u8> region_blocks;
    std::vector<u8> region_tile_pages;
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
    std::vector<u8> video_bits;
    std::vector<u64> semaphore_regions;
    std::vector<u64> semaphore_direct;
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
    std::vector<QmdState> qmd_states;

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

    bool CheckLayout(const Limits& limits, std::string& why) const {
        const auto ceil_div = [](u64 value, u64 unit) {
            return value / unit + (value % unit != 0 ? 1 : 0);
        };
        if (next_memory_handle == 0) {
            why = "next memory handle is zero";
            return false;
        }
        std::unordered_set<u32> handles;
        for (const auto& entry : memory) {
            if (entry.handle == 0 || !handles.insert(entry.handle).second) {
                why = "memory handle " + std::to_string(entry.handle) + " is zero or repeated";
                return false;
            }
            if (next_memory_handle == 0 || entry.handle >= next_memory_handle) {
                why = "memory handle " + std::to_string(entry.handle) +
                      " is not below the next handle " + std::to_string(next_memory_handle);
                return false;
            }
        }
        for (const u8 block : region_blocks) {
            if (block != RegionBlockEmpty && block != RegionBlockFailed &&
                block != RegionBlockWritten) {
                why = "sparse block state " + std::to_string(block) + " can't be restored";
                return false;
            }
        }
        u64 block_pos = 0;
        u64 page_pos = 0;
        std::unordered_set<u64> region_starts;
        region_starts.reserve(regions.size());
        for (const auto& region : regions) {
            if (region.size == 0) {
                why = "sparse region " + std::to_string(region.start) + " has size zero";
                return false;
            }
            if (!region_starts.insert(region.start).second) {
                why = "sparse region " + std::to_string(region.start) + " is repeated";
                return false;
            }
            block_pos += ceil_div(region.size, RegionBlockSize);
            if (region.tiles != 0) {
                page_pos += ceil_div(ceil_div(region.size, limits.page_size), 8);
            }
            if (block_pos > region_blocks.size() || page_pos > region_tile_pages.size()) {
                why = "sparse region " + std::to_string(region.start) + " block data is short";
                return false;
            }
        }
        u64 bit_pos = 0;
        std::unordered_set<u64> video_starts;
        video_starts.reserve(video_regions.size());
        for (const auto& video : video_regions) {
            if (video.size == 0 || video.block_size == 0) {
                why = "video_core region " + std::to_string(video.start) + " has no size";
                return false;
            }
            if (!video_starts.insert(video.start).second) {
                why = "video_core region " + std::to_string(video.start) + " is repeated";
                return false;
            }
            const u64 written = ceil_div(video.size, video.block_size);
            const u64 mapped = ceil_div(video.size, limits.video_tile_size);
            if (video.written_count != written ||
                (video.mapped_count != 0 && video.mapped_count != mapped)) {
                why = "video_core region " + std::to_string(video.start) +
                      " bit counts do not match its geometry";
                return false;
            }
            bit_pos += ceil_div(video.written_count, 8) + ceil_div(video.mapped_count, 8);
            if (bit_pos > video_bits.size()) {
                why = "video_core region " + std::to_string(video.start) + " data is short";
                return false;
            }
        }
        std::unordered_set<u64> only_range_starts;
        for (const auto& range : gpu_only_ranges) {
            if (!only_range_starts.insert(range.address).second) {
                why = "GPU-only range " + std::to_string(range.address) + " is repeated";
                return false;
            }
        }
        std::unordered_set<u64> only_tile_starts;
        for (const auto& tile : gpu_only_tiles) {
            if (!only_tile_starts.insert(tile.address).second) {
                why = "GPU-only tile " + std::to_string(tile.address) + " is repeated";
                return false;
            }
        }
        const auto has_repeated_owner = [](const auto& owners) {
            std::vector<std::pair<u32, u64>> keys;
            keys.reserve(owners.size());
            for (const auto& owner : owners) {
                keys.emplace_back(owner.handle, owner.offset);
            }
            std::sort(keys.begin(), keys.end());
            return std::adjacent_find(keys.begin(), keys.end()) != keys.end();
        };
        if (has_repeated_owner(gpu_only_memory) || has_repeated_owner(shared_memory)) {
            why = "GPU memory owner table repeats a handle and offset";
            return false;
        }
        if (block_pos != region_blocks.size() || page_pos != region_tile_pages.size() ||
            bit_pos != video_bits.size()) {
            why = "region data has trailing bytes";
            return false;
        }
        if (version >= 3 && (semaphore_regions.size() != limits.semaphore_slots ||
                             semaphore_direct.size() != limits.semaphore_words)) {
            why = "semaphore mirror table has " + std::to_string(semaphore_regions.size()) +
                  " slots and " + std::to_string(semaphore_direct.size()) + " words, expected " +
                  std::to_string(limits.semaphore_slots) + " and " +
                  std::to_string(limits.semaphore_words);
            return false;
        }
        return true;
    }

    static void PackBits(std::vector<u8>& out, const std::vector<bool>& bits) {
        const size_t base = out.size();
        out.resize(base + (bits.size() + 7) / 8);
        for (size_t i = 0; i < bits.size(); ++i) {
            if (bits[i]) {
                out[base + i / 8] |= static_cast<u8>(1U << (i % 8));
            }
        }
    }
    static bool UnpackBits(const std::vector<u8>& in, size_t& pos, size_t count,
                           std::vector<bool>& bits) {
        const size_t bytes = count / 8 + (count % 8 != 0 ? 1 : 0);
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

struct Nx2Vi2State {
    static constexpr u32 Version = 1;
    static constexpr std::string_view ReleaseEventName = "nx2:vi2 buffer release";

    u32 version = Version;
    u32 release_syncpoint = ~0U;
    u32 release_value = 0;
    s64 release_time_ns = 0;
    u32 release_queued = 0;
    u32 swap_word = 0;
    u64 presents = 0;
    u32 previous_fence_id = ~0U;
    u32 previous_fence_value = 0;
    s64 next_core_vblank_ns = 0;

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

}
