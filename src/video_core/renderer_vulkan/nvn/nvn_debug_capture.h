// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "common/common_types.h"
#include "video_core/renderer_vulkan/nvn/nvn_screenshot.h"
#include "video_core/surface.h"

namespace Vulkan::Nvn {

struct DebugCaptureRaw {
    std::optional<VideoCore::Surface::PixelFormat> format;
    u32 width{};
    u32 height{};
    PixelRect crop{};
    u64 gpu_addr{};
    bool rescaled{};
    std::vector<u8> data;
    std::string skipped;
};

enum class DebugDepthEncoding : u32 { None = 0, Unorm16 = 1, Unorm24 = 2, Float32 = 3, Stencil8 = 4 };

enum class DebugCaptureEntry : u8 { Image, Buffer, Record };

struct DebugCaptureImage {
    DebugCaptureEntry entry{DebugCaptureEntry::Image};
    std::string name;
    std::string tags;
    VideoCore::Surface::PixelFormat format{};
    std::optional<VideoCore::Surface::PixelFormat> host_blocks;
    u32 width{};
    u32 height{};
    u32 depth{1};
    u32 level{};
    u32 layer{};
    u64 gpu_addr{};
    bool rescaled{};
    DebugDepthEncoding depth_encoding{DebugDepthEncoding::None};
    size_t bytes{};
    std::vector<u8> data;
    std::string skipped;
    bool filled{};
};

struct DebugCaptureOptions {
    bool sampled{};
    bool buffers{};
    size_t sampled_max_bytes{};
    std::vector<u32> sampled_tics;
    size_t max_bytes{size_t{2} << 30};
    size_t max_images{4096};
    size_t max_buffers{65536};
    size_t buffer_max_bytes{size_t{4} << 20};
};

using DebugBufferKey = std::tuple<u64, u32, u32, u64, u64, u64>;

class DebugCaptureFrame {
public:
    explicit DebugCaptureFrame(DebugCaptureOptions options_ = {}) : options{std::move(options_)} {}

    [[nodiscard]] const DebugCaptureOptions& Options() const noexcept {
        return options;
    }
    [[nodiscard]] bool WantSampled(u32 texture_id) const;
    [[nodiscard]] bool FirstSampledUse(u64 scope, const void* storage, u32 level, u32 layer);
    [[nodiscard]] std::optional<size_t> Reserve(std::string base, DebugCaptureImage image);
    [[nodiscard]] std::optional<size_t> ReserveBuffer(std::string tags, size_t bytes);
    void NoteSkippedBuffer(std::string tags, std::string reason);
    void NoteRecord(std::string line);
    [[nodiscard]] bool FirstBufferUse(const DebugBufferKey& key);
    [[nodiscard]] bool FirstPipelineUse(u64 handle);
    [[nodiscard]] std::optional<u64> CachedKey(u64 hash) const;
    void SetKey(u64 hash, u64 key);
    void Fill(size_t index, std::span<const u8> data);
    void FailReadback(size_t index);
    [[nodiscard]] std::vector<DebugCaptureImage> TakeImages();
    [[nodiscard]] bool Truncated() const noexcept {
        return truncated;
    }
    [[nodiscard]] u32 Sequence() const noexcept {
        return sequence;
    }
    [[nodiscard]] size_t RecordedBytes() const noexcept {
        return recorded_bytes;
    }

    u32 passes{};
    u32 draws{};
    u32 dispatches{};

private:
    const DebugCaptureOptions options;
    u32 sequence{};
    size_t recorded_bytes{};
    size_t reserved_images{};
    bool truncated{};
    size_t reserved_buffers{};
    std::vector<std::tuple<u64, const void*, u32, u32>> sampled_seen;
    std::set<DebugBufferKey> buffers_seen;
    std::set<u64> pipelines_seen;
    std::vector<std::pair<u64, u64>> keys;
    std::mutex mutex;
    std::vector<DebugCaptureImage> images;
};

[[nodiscard]] std::string DebugCaptureImageSuffix(const DebugCaptureImage& image);

[[nodiscard]] std::string DebugCaptureShaderList(std::span<const u64> hashes);

[[nodiscard]] std::string DebugCaptureShaderList(std::span<const u64> hashes,
                                                 std::span<const u64> keys);

struct DebugCaptureJob {
    u64 ticket{};
    std::filesystem::path directory;
    u64 frame{};
    double seconds{};
    u64 after_draws{};
    Picture picture{};
    std::vector<u8> picture_pixels;
    DebugCaptureRaw raw;
    std::string census;
    std::string census_summary;
    std::vector<DebugCaptureImage> images;
    std::optional<u32> passes;
    std::optional<u32> draws;
    std::optional<u32> dispatches;
    bool buffers{};
    u32 present_sequence{};
    bool collect_truncated{};
};

struct DebugCaptureLimits {
    size_t max_bytes{size_t{2} << 30};
    size_t max_images{4096};
};

struct DebugCaptureOutcome {
    std::string error;
    size_t images{};
    size_t buffers{};
    size_t buffer_files{};
    size_t bytes{};
    bool truncated{};
    bool aborted{};
};

[[nodiscard]] DebugCaptureOutcome WriteDebugCapture(const DebugCaptureJob& job,
                                                    const DebugCaptureLimits& limits,
                                                    const std::function<bool()>& live);

class DebugCaptureWriter {
public:
    explicit DebugCaptureWriter(DebugCaptureLimits limits = {}, size_t max_queued = 2);
    ~DebugCaptureWriter();

    DebugCaptureWriter(const DebugCaptureWriter&) = delete;
    DebugCaptureWriter& operator=(const DebugCaptureWriter&) = delete;

    [[nodiscard]] const DebugCaptureLimits& Limits() const noexcept {
        return limits;
    }
    [[nodiscard]] double Seconds() const;
    [[nodiscard]] bool Enqueue(DebugCaptureJob job);
    void WaitIdle();

private:
    void Loop();

    const DebugCaptureLimits limits;
    const size_t max_queued;
    const std::chrono::steady_clock::time_point start;
    std::mutex mutex;
    std::condition_variable ready;
    std::condition_variable idle;
    std::deque<DebugCaptureJob> queue;
    bool busy{};
    bool stop{};
    std::thread thread;
};

}
