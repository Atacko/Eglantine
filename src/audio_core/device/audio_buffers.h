// SPDX-FileCopyrightText: Copyright 2025 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <type_traits>

#include "common/savestate/archive.h"

#include <array>
#include <mutex>
#include <span>
#include <vector>
#include <boost/container/static_vector.hpp>

#include "audio_buffer.h"
#include "audio_core/device/device_session.h"
#include "core/core_timing.h"

namespace AudioCore {

constexpr s32 BufferAppendLimit = 4;
inline constexpr u64 MaxSaveStateBufferSize = u64{64} * 1024 * 1024;

template <size_t N>
[[nodiscard]] inline bool ActiveAudioBufferSizesFit(const std::array<AudioBuffer, N>& ring,
                                                    s32 limit, s32 end_index, s32 count) {
    for (s32 i = count; i > 0; --i) {
        s32 index = end_index - i;
        if (index < 0) {
            index += limit;
        }
        if (ring[index].size > MaxSaveStateBufferSize) {
            return false;
        }
    }
    return true;
}

template <size_t N>
[[nodiscard]] inline bool ValidateAudioBufferRingState(const std::array<AudioBuffer, N>& ring,
                                                       s32 released_index, s32 released_count,
                                                       s32 registered_index, s32 registered_count,
                                                       s32 appended_index, s32 appended_count,
                                                       u32 saved_limit, u32 expected_limit,
                                                       Common::SaveState::Archive& ar) {
    if (saved_limit == 0 || saved_limit > N || saved_limit != expected_limit) {
        ar.Fail("audio buffer ring append_limit is out of range");
        return false;
    }
    const auto limit = static_cast<s32>(saved_limit);
    const auto valid_index = [limit](s32 index) { return index >= 0 && index < limit; };
    if (!valid_index(released_index) || !valid_index(registered_index) ||
        !valid_index(appended_index)) {
        ar.Fail("audio buffer ring index is out of range");
        return false;
    }
    if (released_count < 0 || registered_count < 0 || appended_count < 0) {
        ar.Fail("audio buffer ring count is negative");
        return false;
    }
    const u64 total_count = static_cast<u64>(released_count) +
                            static_cast<u64>(registered_count) +
                            static_cast<u64>(appended_count);
    if (total_count > saved_limit) {
        ar.Fail("audio buffer ring total count exceeds append_limit");
        return false;
    }
    const auto rewind = [limit](s32 index, s32 count) {
        s32 start = index - count;
        if (start < 0) {
            start += limit;
        }
        return start;
    };
    const bool cursors_valid =
        registered_count > 0
            ? (released_index == rewind(registered_index, registered_count) &&
               registered_index == rewind(appended_index, appended_count))
            : (released_index == rewind(appended_index, appended_count));
    if (!cursors_valid) {
        ar.Fail("audio buffer ring cursors are inconsistent");
        return false;
    }
    if (!ActiveAudioBufferSizesFit(ring, limit, registered_index, registered_count) ||
        !ActiveAudioBufferSizesFit(ring, limit, appended_index, appended_count)) {
        ar.Fail("audio buffer size exceeds the supported bound");
        return false;
    }
    return true;
}

template <size_t N>
class AudioBuffers {
public:
    explicit AudioBuffers(size_t limit) : append_limit{static_cast<u32>(limit)} {}

    void AppendBuffer(const AudioBuffer& buffer) {
        std::scoped_lock l{lock};
        buffers[appended_index] = buffer;
        appended_count++;
        appended_index = (appended_index + 1) % append_limit;
    }

    void RegisterBuffers(boost::container::static_vector<AudioBuffer, N>& out_buffers) {
        std::scoped_lock l{lock};
        const s32 to_register{(std::min)((std::min)(appended_count, BufferAppendLimit),
                                       BufferAppendLimit - registered_count)};

        for (s32 i = 0; i < to_register; i++) {
            s32 index{appended_index - appended_count};
            if (index < 0) {
                index += N;
            }

            out_buffers.push_back(buffers[index]);
            registered_count++;
            registered_index = (registered_index + 1) % append_limit;

            appended_count--;
            if (appended_count == 0) {
                break;
            }
        }
    }

    void ReleaseBuffer(s32 index, s64 timestamp) {
        std::scoped_lock l{lock};
        buffers[index].played_timestamp = timestamp;

        registered_count--;
        released_count++;
        released_index = (released_index + 1) % append_limit;
    }

    bool ReleaseBuffers(const Core::Timing::CoreTiming& core_timing, const DeviceSession& session,
                        bool force) {
        std::scoped_lock l{lock};
        bool buffer_released{false};
        while (registered_count > 0) {
            auto index{registered_index - registered_count};
            if (index < 0) {
                index += N;
            }

            if (!force && !session.IsBufferConsumed(buffers[index])) {
                break;
            }

            session.ReleaseBuffer(buffers[index]);

            ReleaseBuffer(index, core_timing.GetGlobalTimeNs().count());
            buffer_released = true;
        }

        return buffer_released || registered_count == 0;
    }

    u32 GetReleasedBuffers(std::span<u64> tags) {
        std::scoped_lock l{lock};
        u32 released{0};

        while (released_count > 0) {
            auto index{released_index - released_count};
            if (index < 0) {
                index += N;
            }

            auto& buffer{buffers[index]};
            released_count--;

            auto tag{buffer.tag};
            buffer.played_timestamp = 0;
            buffer.samples = 0;
            buffer.tag = 0;
            buffer.size = 0;

            if (tag == 0) {
                break;
            }

            if (released < tags.size()) {
                tags[released] = tag;
            }

            released++;

            if (released >= tags.size()) {
                break;
            }
        }

        return released;
    }

    u32 GetRegisteredAppendedBuffers(
        boost::container::static_vector<AudioBuffer, N>& buffers_flushed, u32 max_buffers,
        u64* unregistered_frames = nullptr) {
        std::scoped_lock l{lock};
        if (registered_count + appended_count == 0) {
            return 0;
        }

        size_t buffers_to_flush{
            (std::min)(static_cast<u32>(registered_count + appended_count), max_buffers)};
        if (buffers_to_flush == 0) {
            return 0;
        }

        while (registered_count > 0) {
            auto index{registered_index - registered_count};
            if (index < 0) {
                index += N;
            }

            buffers_flushed.push_back(buffers[index]);

            registered_count--;
            released_count++;
            released_index = (released_index + 1) % append_limit;

            if (buffers_flushed.size() >= buffers_to_flush) {
                break;
            }
        }

        while (appended_count > 0) {
            auto index{appended_index - appended_count};
            if (index < 0) {
                index += N;
            }

            buffers_flushed.push_back(buffers[index]);
            if (unregistered_frames != nullptr) {
                *unregistered_frames +=
                    buffers[index].end_timestamp - buffers[index].start_timestamp;
            }

            appended_count--;
            released_count++;
            released_index = (released_index + 1) % append_limit;

            if (buffers_flushed.size() >= buffers_to_flush) {
                break;
            }
        }

        return static_cast<u32>(buffers_flushed.size());
    }

    bool ContainsBuffer(const u64 tag) const {
        std::scoped_lock l{lock};
        const auto registered_buffers{appended_count + registered_count + released_count};

        if (registered_buffers == 0) {
            return false;
        }

        auto index{released_index - released_count};
        if (index < 0) {
            index += append_limit;
        }

        for (s32 i = 0; i < registered_buffers; i++) {
            if (buffers[index].tag == tag) {
                return true;
            }
            index = (index + 1) % append_limit;
        }

        return false;
    }

    u32 GetAppendedRegisteredCount() const {
        std::scoped_lock l{lock};
        return appended_count + registered_count;
    }

    u32 GetTotalBufferCount() const {
        std::scoped_lock l{lock};
        return static_cast<u32>(appended_count + registered_count + released_count);
    }

    bool FlushBuffers(u32& buffers_released, u64& unregistered_frames) {
        std::scoped_lock l{lock};
        boost::container::static_vector<AudioBuffer, N> buffers_flushed{};

        unregistered_frames = 0;
        buffers_released =
            GetRegisteredAppendedBuffers(buffers_flushed, append_limit, &unregistered_frames);

        if (registered_count > 0) {
            return false;
        }

        if (static_cast<u32>(released_count + appended_count) > append_limit) {
            return false;
        }

        return true;
    }

    u64 GetNextTimestamp() const {
        std::scoped_lock l{lock};
        auto index{appended_index - 1};
        if (index < 0) {
            index += append_limit;
        }
        return buffers[index].end_timestamp;
    }

    void DoSaveState(Common::SaveState::Archive& ar) {
        static_assert(std::is_trivially_copyable_v<AudioBuffer>);
        std::scoped_lock l{lock};
        if (!ar.IsReading()) {
            if (!ValidateAudioBufferRingState(buffers, released_index, released_count,
                                              registered_index, registered_count, appended_index,
                                              appended_count, append_limit, append_limit, ar)) {
                return;
            }
            ar.DoBytes(buffers.data(), sizeof(buffers));
            ar.Do(released_index);
            ar.Do(released_count);
            ar.Do(registered_index);
            ar.Do(registered_count);
            ar.Do(appended_index);
            ar.Do(appended_count);
            ar.Do(append_limit);
            return;
        }
        SaveStateData data{};
        if (!ReadAndValidateSaveState(ar, data)) {
            return;
        }
        buffers = data.buffers;
        released_index = data.released_index;
        released_count = data.released_count;
        registered_index = data.registered_index;
        registered_count = data.registered_count;
        appended_index = data.appended_index;
        appended_count = data.appended_count;
        append_limit = data.append_limit;
    }

    bool ValidateSaveState(Common::SaveState::Archive& ar) const {
        std::scoped_lock l{lock};
        SaveStateData data{};
        return ReadAndValidateSaveState(ar, data);
    }

    void GetRegisteredBuffers(boost::container::static_vector<AudioBuffer, N>& out_buffers) const {
        std::scoped_lock l{lock};
        for (s32 i = registered_count; i > 0; --i) {
            s32 index{registered_index - i};
            if (index < 0) {
                index += N;
            }
            out_buffers.push_back(buffers[index]);
        }
    }

private:
    struct SaveStateData {
        std::array<AudioBuffer, N> buffers{};
        s32 released_index{};
        s32 released_count{};
        s32 registered_index{};
        s32 registered_count{};
        s32 appended_index{};
        s32 appended_count{};
        u32 append_limit{};
    };

    bool ReadAndValidateSaveState(Common::SaveState::Archive& ar, SaveStateData& out) const {
        static_assert(std::is_trivially_copyable_v<AudioBuffer>);
        ar.DoBytes(out.buffers.data(), sizeof(out.buffers));
        ar.Do(out.released_index);
        ar.Do(out.released_count);
        ar.Do(out.registered_index);
        ar.Do(out.registered_count);
        ar.Do(out.appended_index);
        ar.Do(out.appended_count);
        ar.Do(out.append_limit);
        if (!ar.Ok()) {
            return false;
        }
        return ValidateAudioBufferRingState(out.buffers, out.released_index, out.released_count,
                                            out.registered_index, out.registered_count,
                                            out.appended_index, out.appended_count,
                                            out.append_limit, append_limit, ar);
    }
    mutable std::recursive_mutex lock{};
    std::array<AudioBuffer, N> buffers{};
    s32 released_index{};
    s32 released_count{};
    s32 registered_index{};
    s32 registered_count{};
    s32 appended_index{};
    s32 appended_count{};
    u32 append_limit{};
};

}
