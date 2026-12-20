// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <vector>

#include "common/common_types.h"
#include "video_core/surface.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {

class Device;
class ImageView;
class MemoryAllocator;
class Sampler;
class Scheduler;

class FrameDumpSchedule {
public:
    enum class Step { None, Start, Finish };

    void Configure(std::string_view at, std::filesystem::path trigger_file, bool sampled);
    bool Arm(bool sampled, bool buffers, u64 ticket);
    Step Tick(double elapsed_seconds);
    void Abort();

    [[nodiscard]] bool Capturing() const noexcept {
        return capturing;
    }
    [[nodiscard]] bool Armed() const noexcept {
        return enabled && !done;
    }
    [[nodiscard]] bool Sampled() const noexcept {
        return sampled;
    }
    [[nodiscard]] bool Buffers() const noexcept {
        return buffers;
    }
    [[nodiscard]] u64 Frame() const noexcept {
        return frame;
    }
    [[nodiscard]] u64 CaptureId() const noexcept {
        return capture_id;
    }

private:
    void SetCapturing(bool value);

    bool enabled{};
    bool sampled{};
    bool buffers{};
    bool capturing{};
    bool done{};
    std::filesystem::path trigger_file;
    u64 trigger_frame{~0ULL};
    double trigger_seconds{std::numeric_limits<double>::infinity()};
    u64 frame{};
    u64 capture_id{};
};

[[nodiscard]] bool RecordingSampledTextures() noexcept;

[[nodiscard]] bool RecordingWrittenImages() noexcept;

struct FrameDumpPreview {
    std::string stats;
    std::vector<u8> png;
};

[[nodiscard]] FrameDumpPreview MakeFrameDumpPreview(VideoCore::Surface::PixelFormat format,
                                                    u32 width, u32 height,
                                                    std::span<const u8> data);

[[nodiscard]] FrameDumpPreview MakeFrameDumpDepthPreview(u32 depth_encoding, u32 width, u32 height,
                                                         std::span<const u8> data);

class FrameDump {
public:
    struct Sampled {
        u32 stage;
        u32 tic;
        ImageView* view;
        const Sampler* sampler;
    };

    struct BoundBuffer {
        u32 stage;
        bool storage;
        u32 index;
        bool written;
        GPUVAddr gpu_addr;
        u64 device_addr;
        u32 bound_size;
        u32 size;
        bool gpu_modified;
        VkBuffer host;
        u32 host_offset;
        std::vector<u8> guest;
    };

    struct DrawArgs {
        u32 topology;
        bool indexed;
        u32 vertex_first;
        u32 vertex_count;
        u32 index_first;
        u32 index_count;
        u32 index_format;
        u32 base_vertex;
        u32 base_instance;
        u32 instance_count;
        bool indirect;
        bool include_count;
        bool from_record;
        bool indirect_gpu_modified;
        GPUVAddr indirect_addr;
        GPUVAddr count_addr;
        u32 max_draws;
        u32 stride;
        std::vector<u32> indirect_words;
        std::vector<std::pair<u32, u32>> attributes;
        std::vector<std::pair<u32, u32>> streams;
    };

    struct VertexInput {
        s32 slot;
        GPUVAddr gpu_addr;
        u64 device_addr;
        u32 bound_size;
        u32 size;
        bool gpu_modified;
        VkBuffer host;
        u32 host_offset;
        std::vector<u8> guest;
    };

    explicit FrameDump(const Device& device, MemoryAllocator& memory_allocator,
                       Scheduler& scheduler);
    ~FrameDump();

    [[nodiscard]] bool Capturing() const noexcept {
        return schedule.Capturing();
    }

    [[nodiscard]] bool CapturingSampled() const noexcept {
        return schedule.Capturing() && schedule.Sampled();
    }

    [[nodiscard]] bool CapturingBuffers() const noexcept {
        return schedule.Capturing() && schedule.Buffers();
    }

    bool NoteSampled(std::span<const Sampled> textures);
    void NoteDispatchSampled(u64 shader_hash, std::span<const Sampled> textures);
    bool NoteBuffers(bool compute, std::span<const u64> shader_hashes,
                     std::span<BoundBuffer> buffers);
    bool NoteHostBuffer(u32 descriptor, VkBuffer host, u64 offset, u64 size);
    bool NoteDrawInputs(std::span<const u64> shader_hashes, const DrawArgs& args,
                        std::span<VertexInput> inputs);
    void NoteLaunch(u64 shader_hash, const std::array<u32, 3>& grid,
                    const std::array<u32, 3>& block, std::optional<GPUVAddr> indirect,
                    std::optional<std::array<u32, 3>> indirect_grid);
    void NoteKeys(std::span<const u64> shader_hashes, std::span<const u64> keys);

    bool BeginPass(const void* framebuffer, std::span<ImageView* const> colors,
                   ImageView* depth_stencil = nullptr);
    void NoteDraw(std::span<const u64> shader_hashes, VkPipeline pipeline, bool linked,
                  const std::function<std::string()>& details);
    bool EndPass();
    void CaptureDispatch(u64 shader_hash, std::span<ImageView* const> written);
    void CapturePresent(ImageView& view);
    void DrainIfFull();
    void TickFrame();
    void Arm(std::filesystem::path directory, bool sampled, bool buffers, u64 ticket,
             size_t sampled_max_bytes = 0, std::vector<u32> sampled_tics = {});

private:
    enum class DepthEncoding { None, Unorm16, Unorm24, Float32, Stencil8 };

    struct Target {
        u32 slot;
        VkImage image;
        VideoCore::Surface::PixelFormat format;
        u32 width;
        u32 height;
        u32 depth;
        s32 level;
        s32 layer;
        GPUVAddr gpu_addr;
        bool rescaled;
        bool msaa;
        DepthEncoding depth_encoding;
        std::optional<VideoCore::Surface::PixelFormat> host_blocks{};
        VkImage view_image{};
        s32 view_mip_count{1};
    };

    struct Readback {
        vk::Buffer buffer;
        Target target;
        std::string name;
        std::string tags;
        bool raw{};
        size_t bytes{};
    };

    struct Job {
        Target target{};
        std::string name;
        std::string tags;
        std::vector<u8> data;
        bool raw{};
        bool summary{};
        bool truncated{};
        u64 ticket{};
    };

    std::optional<Target> MakeTarget(ImageView& view, u32 slot, bool stencil = false) const;
    std::string ShaderList(std::span<const u64> hashes) const;
    std::string KeyOf(u64 shader_hash) const;
    static u32 TexelBytes(const Target& target);
    static size_t ImageBytes(const Target& target);
    static int Decode(const Target& target, const u8* pixel, std::array<float, 4>& out);
    bool Record(const Target& target, std::string name, std::string tags);
    bool RecordSampled(const Sampled& texture, u32 index, std::string name, std::string tags);
    bool RecordBuffer(VkBuffer source, u32 offset, u32 size, std::string tags);
    void Drain();
    void Enqueue(Job job);
    void WriterLoop();
    void Write(const Job& job);
    void WriteBuffer(const Job& job);
    void WriteFile(const std::string& name, std::span<const u8> data);
    void StopWriter();
    void EnqueueSummary(u64 ticket, bool aborted);
    void AbortCanceledCapture();

    const Device& device;
    MemoryAllocator& memory_allocator;
    Scheduler& scheduler;

    FrameDumpSchedule schedule;
    bool truncated{};
    std::filesystem::path directory;
    std::chrono::steady_clock::time_point start;

    std::ofstream manifest;
    std::vector<Readback> readbacks;
    size_t pending_bytes{};
    size_t recorded_bytes{};
    size_t sampled_max_bytes{};
    std::vector<u32> sampled_tics;
    size_t written_bytes{};
    u32 sequence{};
    u32 images{};

    const void* pass_framebuffer{};
    std::vector<Target> pass_targets;
    std::vector<u64> pass_hashes;
    std::vector<std::pair<GPUVAddr, u32>> pass_sampled;
    std::vector<std::tuple<u64, GPUVAddr, u32>> dispatch_sampled;
    using SeenBuffer = std::pair<std::tuple<u64, bool, u32, u64, u32>, u64>;
    std::vector<SeenBuffer> seen_buffers;
    std::vector<std::tuple<VkBuffer, u64, u64>> seen_host_buffers;
    std::vector<std::pair<u64, u32>> seen_vertex_inputs;
    std::vector<VkPipeline> seen_pipelines;
    std::vector<u64> written_buffers;
    std::vector<std::pair<u64, u64>> shader_keys;
    u32 pass_index{};
    u32 pass_first_draw{};
    u32 draws{};
    u32 dispatches{};

    std::thread writer;
    std::mutex queue_mutex;
    std::condition_variable queue_ready;
    std::deque<Job> queue;
    bool stop_writer{};
};

}
