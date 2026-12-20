// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <exception>
#include <fstream>
#include <span>
#include <utility>

#include <fmt/format.h>

#include "common/cityhash.h"
#include "common/diag_image.h"
#include "common/fs/fs_util.h"
#include "common/logging.h"
#include "common/zstd_compression.h"
#include "video_core/nx2_debug_control.h"
#include "video_core/renderer_vulkan/nvn/nvn_debug_capture.h"
#include "video_core/renderer_vulkan/vk_frame_dump.h"
#include "video_core/texture_cache/decode_bc.h"
#include "video_core/texture_cache/formatter.h"

namespace Vulkan::Nvn {

namespace {

constexpr const char* PRESENTATION_PNG = "present.png";

std::string RawName(const DebugCaptureJob& job) {
    const DebugCaptureRaw& raw = job.raw;
    const std::string format = raw.format ? fmt::format("{}", *raw.format) : "unknown";
    return fmt::format("{:04}_present_{}_{}x{}_{:x}", job.present_sequence, format, raw.width,
                       raw.height, raw.gpu_addr);
}

bool WriteBinary(const std::filesystem::path& path, std::span<const u8> data) {
    std::ofstream file{path, std::ios::binary | std::ios::trunc};
    file.write(reinterpret_cast<const char*>(data.data()),
               static_cast<std::streamsize>(data.size()));
    return static_cast<bool>(file);
}

std::string OptionalCount(const std::optional<u32>& value) {
    return value ? std::to_string(*value) : "null";
}

std::string Summary(const DebugCaptureJob& job, const DebugCaptureOutcome& outcome) {
    return fmt::format(
        R"({{"kind":"summary","vtx_hle":true,"images":{},"bytes":{},"passes":{},)"
        R"("captured_draws":{},"captured_dispatches":{},{}"truncated":{}{}{}{}}})",
        outcome.images, outcome.bytes, OptionalCount(job.passes), OptionalCount(job.draws),
        OptionalCount(job.dispatches),
        job.buffers ? fmt::format(R"("buffers":{},"buffer_files":{},)", outcome.buffers,
                                  outcome.buffer_files)
                    : std::string{},
        outcome.truncated || job.collect_truncated, job.census_summary.empty() ? "" : ",",
        job.census_summary, outcome.aborted ? R"(,"aborted":true)" : "");
}

std::string WriteBuffer(const DebugCaptureJob& job, const DebugCaptureImage& entry,
                        DebugCaptureOutcome& outcome, std::set<u64>& written,
                        std::string& error) {
    std::string skipped = entry.skipped;
    if (skipped.empty() && (!entry.filled || entry.data.size() < entry.bytes)) {
        skipped = "readback";
    }
    if (!skipped.empty()) {
        return fmt::format(R"({{{},"skipped":"{}"}})", entry.tags, skipped);
    }
    const u64 hash =
        Common::CityHash64(reinterpret_cast<const char*>(entry.data.data()), entry.data.size());
    const std::string name = fmt::format("buffer_{:016x}.bin.zst", hash);
    if (written.insert(hash).second) {
        const std::vector<u8> compressed =
            Common::Compression::CompressDataZSTDDefault(entry.data.data(), entry.data.size());
        if (!WriteBinary(job.directory / name, compressed)) {
            error = fmt::format("cannot write {}", name);
            return {};
        }
        outcome.bytes += compressed.size();
        ++outcome.buffer_files;
    }
    ++outcome.buffers;
    return fmt::format(R"({{{},"hash":"{:016x}","raw":"{}"}})", entry.tags, hash, name);
}

std::string ImageHeader(const DebugCaptureImage& image) {
    return fmt::format(R"("name":"{}",{},"format":"{}","width":{},"height":{},"depth":{},)"
                       R"("level":{},"layer":{},"gpu_addr":"{:#x}")",
                       image.name, image.tags, image.format, image.width, image.height,
                       image.depth, image.level, image.layer, image.gpu_addr);
}

FrameDumpPreview BlockPreview(const DebugCaptureImage& image) {
    using VideoCore::Surface::PixelFormat;
    const PixelFormat blocks = *image.host_blocks;
    const u32 bytes = VideoCommon::ConvertedBytesPerBlock(blocks);
    const size_t needed = static_cast<size_t>((image.width + 3) / 4) * ((image.height + 3) / 4) *
                          VideoCore::Surface::BytesPerBlock(blocks);
    if (bytes == 0 || image.data.size() < needed) {
        return {};
    }
    std::vector<u8> decoded(static_cast<size_t>(image.width) * image.height * bytes);
    VideoCommon::BufferImageCopy copy{};
    copy.image_subresource.num_layers = 1;
    copy.image_extent = {image.width, image.height, 1};
    copy.buffer_row_length = (image.width + 3) / 4 * 4;
    VideoCommon::DecompressBCn(image.data, decoded, copy, blocks);
    const bool srgb = VideoCore::Surface::IsPixelFormatSRGB(blocks);
    const PixelFormat format = bytes == 1   ? PixelFormat::R8_UNORM
                               : bytes == 2 ? PixelFormat::R8G8_UNORM
                               : bytes == 8 ? PixelFormat::R16G16B16A16_FLOAT
                               : srgb       ? PixelFormat::A8B8G8R8_SRGB
                                            : PixelFormat::A8B8G8R8_UNORM;
    return MakeFrameDumpPreview(format, image.width, image.height, decoded);
}

FrameDumpPreview ImagePreview(const DebugCaptureImage& image) {
    if (image.host_blocks) {
        return BlockPreview(image);
    }
    if (image.depth_encoding != DebugDepthEncoding::None) {
        return MakeFrameDumpDepthPreview(static_cast<u32>(image.depth_encoding), image.width,
                                         image.height * image.depth, image.data);
    }
    return MakeFrameDumpPreview(image.format, image.width, image.height * image.depth, image.data);
}

std::string WriteImage(const DebugCaptureJob& job, const DebugCaptureImage& image,
                       DebugCaptureOutcome& outcome, std::set<u64>& written, std::string& error) {
    if (image.entry == DebugCaptureEntry::Record) {
        return image.tags;
    }
    if (image.entry == DebugCaptureEntry::Buffer) {
        return WriteBuffer(job, image, outcome, written, error);
    }
    std::string skipped = image.skipped;
    if (skipped.empty() && (!image.filled || image.data.size() < image.bytes)) {
        skipped = "readback";
    }
    if (!skipped.empty()) {
        return fmt::format(R"({{{},"skipped":"{}"}})", ImageHeader(image), skipped);
    }
    const std::vector<u8> compressed =
        Common::Compression::CompressDataZSTDDefault(image.data.data(), image.data.size());
    if (!WriteBinary(job.directory / (image.name + ".raw.zst"), compressed)) {
        error = fmt::format("cannot write {}.raw.zst", image.name);
        return {};
    }
    outcome.bytes += compressed.size();
    ++outcome.images;
    const FrameDumpPreview preview = ImagePreview(image);
    std::string png = "null";
    if (!preview.png.empty() && WriteBinary(job.directory / (image.name + ".png"), preview.png)) {
        outcome.bytes += preview.png.size();
        png = fmt::format("\"{}.png\"", image.name);
    }
    return fmt::format(R"({{{},"rescaled":{},"depth_encoding":{},"raw":"{}.raw.zst","png":{}{}{}}})",
                       ImageHeader(image), image.rescaled,
                       static_cast<u32>(image.depth_encoding), image.name, png, preview.stats,
                       image.host_blocks
                           ? fmt::format(R"(,"host_format":"{}","preview":"decoded")",
                                         *image.host_blocks)
                           : std::string{});
}

}

bool DebugCaptureFrame::WantSampled(u32 texture_id) const {
    return options.sampled &&
           (options.sampled_tics.empty() ||
            std::ranges::find(options.sampled_tics, texture_id) != options.sampled_tics.end());
}

bool DebugCaptureFrame::FirstSampledUse(u64 scope, const void* storage, u32 level, u32 layer) {
    const std::tuple<u64, const void*, u32, u32> key{scope, storage, level, layer};
    if (std::ranges::find(sampled_seen, key) != sampled_seen.end()) {
        return false;
    }
    sampled_seen.push_back(key);
    return true;
}

std::optional<size_t> DebugCaptureFrame::ReserveBuffer(std::string tags, size_t bytes) {
    if (reserved_buffers >= options.max_buffers || recorded_bytes + bytes > options.max_bytes) {
        truncated = true;
        return std::nullopt;
    }
    recorded_bytes += bytes;
    ++reserved_buffers;
    DebugCaptureImage entry;
    entry.entry = DebugCaptureEntry::Buffer;
    entry.tags = std::move(tags);
    entry.bytes = bytes;
    std::scoped_lock lock{mutex};
    images.push_back(std::move(entry));
    return images.size() - 1;
}

void DebugCaptureFrame::NoteSkippedBuffer(std::string tags, std::string reason) {
    DebugCaptureImage entry;
    entry.entry = DebugCaptureEntry::Buffer;
    entry.tags = std::move(tags);
    entry.skipped = std::move(reason);
    std::scoped_lock lock{mutex};
    images.push_back(std::move(entry));
}

void DebugCaptureFrame::NoteRecord(std::string line) {
    DebugCaptureImage entry;
    entry.entry = DebugCaptureEntry::Record;
    entry.tags = std::move(line);
    std::scoped_lock lock{mutex};
    images.push_back(std::move(entry));
}

bool DebugCaptureFrame::FirstBufferUse(const DebugBufferKey& key) {
    return buffers_seen.insert(key).second;
}

bool DebugCaptureFrame::FirstPipelineUse(u64 handle) {
    return pipelines_seen.insert(handle).second;
}

std::optional<u64> DebugCaptureFrame::CachedKey(u64 hash) const {
    const auto it = std::ranges::find(keys, hash, &std::pair<u64, u64>::first);
    return it != keys.end() ? std::optional<u64>{it->second} : std::nullopt;
}

void DebugCaptureFrame::SetKey(u64 hash, u64 key) {
    if (!CachedKey(hash)) {
        keys.emplace_back(hash, key);
    }
}

std::optional<size_t> DebugCaptureFrame::Reserve(std::string base, DebugCaptureImage image) {
    image.name = fmt::format("{:04}_{}{}", sequence++, base, DebugCaptureImageSuffix(image));
    const bool readback = image.skipped.empty();
    if (readback) {
        if (truncated || reserved_images >= options.max_images ||
            recorded_bytes + image.bytes > options.max_bytes) {
            truncated = true;
            return std::nullopt;
        }
        recorded_bytes += image.bytes;
        ++reserved_images;
    }
    std::scoped_lock lock{mutex};
    images.push_back(std::move(image));
    if (!readback) {
        return std::nullopt;
    }
    return images.size() - 1;
}

void DebugCaptureFrame::Fill(size_t index, std::span<const u8> data) {
    std::scoped_lock lock{mutex};
    if (index >= images.size()) {
        return;
    }
    DebugCaptureImage& image = images[index];
    const size_t bytes = (std::min)(image.bytes, data.size());
    image.data.assign(data.begin(), data.begin() + bytes);
    image.filled = bytes == image.bytes;
}

void DebugCaptureFrame::FailReadback(size_t index) {
    std::scoped_lock lock{mutex};
    if (index < images.size()) {
        images[index].data.clear();
        images[index].filled = false;
    }
}

std::vector<DebugCaptureImage> DebugCaptureFrame::TakeImages() {
    std::scoped_lock lock{mutex};
    return std::move(images);
}

std::string DebugCaptureImageSuffix(const DebugCaptureImage& image) {
    return image.depth > 1 ? fmt::format("_{}_{}x{}x{}_{:x}", image.format, image.width,
                                         image.height, image.depth, image.gpu_addr)
                           : fmt::format("_{}_{}x{}_{:x}", image.format, image.width,
                                         image.height, image.gpu_addr);
}

std::string DebugCaptureShaderList(std::span<const u64> hashes) {
    std::string shaders;
    for (const u64 hash : hashes) {
        shaders += fmt::format("{}\"{:016x}\"", shaders.empty() ? "" : ",", hash);
    }
    return fmt::format(R"("shaders":[{}])", shaders);
}

std::string DebugCaptureShaderList(std::span<const u64> hashes, std::span<const u64> keys) {
    std::string shaders;
    std::string names;
    for (size_t i = 0; i < hashes.size(); ++i) {
        const char* const separator = shaders.empty() ? "" : ",";
        shaders += fmt::format("{}\"{:016x}\"", separator, hashes[i]);
        const u64 key = i < keys.size() ? keys[i] : 0;
        names += key != 0 ? fmt::format("{}\"{:016x}\"", separator, key)
                          : fmt::format("{}\"\"", separator);
    }
    return fmt::format(R"("shaders":[{}],"keys":[{}])", shaders, names);
}

DebugCaptureOutcome WriteDebugCapture(const DebugCaptureJob& job, const DebugCaptureLimits& limits,
                                      const std::function<bool()>& live) {
    DebugCaptureOutcome outcome;
    std::error_code error;
    std::filesystem::create_directories(job.directory, error);
    const auto manifest_path = job.directory / "manifest.jsonl";
    std::ofstream manifest{manifest_path, std::ios::trunc};
    if (!manifest) {
        outcome.error = fmt::format("cannot write {}", manifest_path.string());
        return outcome;
    }
    const Picture& picture = job.picture;
    manifest << fmt::format(
                    R"({{"kind":"frame","frame":{},"seconds":{:.3f},"vtx_hle":true,)"
                    R"("image":"{}","width":{},"height":{}}})",
                    job.frame, job.seconds, PRESENTATION_PNG, picture.width, picture.height)
             << '\n';
    manifest.flush();
    if (!live()) {
        outcome.aborted = true;
        manifest << Summary(job, outcome) << '\n';
        return outcome;
    }
    std::set<u64> written;
    for (const DebugCaptureImage& image : job.images) {
        if (!live()) {
            outcome.aborted = true;
            manifest << Summary(job, outcome) << '\n';
            return outcome;
        }
        std::string write_error;
        const std::string line = WriteImage(job, image, outcome, written, write_error);
        if (!write_error.empty()) {
            outcome.error = std::move(write_error);
            return outcome;
        }
        manifest << line << '\n';
    }
    manifest.flush();

    std::vector<u8> rgba(static_cast<size_t>(picture.width) * picture.height * 4);
    if (!ConvertPicture(job.picture_pixels, picture, false, rgba)) {
        outcome.error = "the VTX-HLE present picture could not be read back";
        return outcome;
    }
    for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
        std::swap(rgba[i], rgba[i + 2]);
        rgba[i + 3] = 0xff;
    }
    const auto presentation = job.directory / PRESENTATION_PNG;
    if (!Common::DiagRequest::WritePng(presentation, picture.width, picture.height, rgba)) {
        outcome.error = fmt::format("cannot write {}", presentation.string());
        return outcome;
    }
    outcome.bytes += static_cast<size_t>(std::filesystem::file_size(presentation, error));

    const DebugCaptureRaw& raw = job.raw;
    const std::string name = RawName(job);
    std::string skipped = raw.skipped;
    std::string raw_file = "null";
    std::string png = fmt::format("\"{}\"", PRESENTATION_PNG);
    std::string preview_source = "presentation";
    std::string stats;
    if (skipped == "size") {
        outcome.truncated = true;
    }
    if (skipped.empty() && (!raw.format || raw.data.empty())) {
        skipped = "format";
    }
    if (skipped.empty() &&
        (raw.data.size() > limits.max_bytes || outcome.images >= limits.max_images)) {
        skipped = "size";
        outcome.truncated = true;
    }
    if (skipped.empty() && !live()) {
        outcome.aborted = true;
        manifest << Summary(job, outcome) << '\n';
        return outcome;
    }
    if (skipped.empty()) {
        const std::vector<u8> compressed =
            Common::Compression::CompressDataZSTDDefault(raw.data.data(), raw.data.size());
        if (!WriteBinary(job.directory / (name + ".raw.zst"), compressed)) {
            outcome.error = fmt::format("cannot write {}.raw.zst", name);
            return outcome;
        }
        outcome.bytes += compressed.size();
        ++outcome.images;
        raw_file = fmt::format("\"{}.raw.zst\"", name);
        const FrameDumpPreview preview =
            MakeFrameDumpPreview(*raw.format, raw.width, raw.height, raw.data);
        stats = preview.stats;
        if (!preview.png.empty() && WriteBinary(job.directory / (name + ".png"), preview.png)) {
            outcome.bytes += preview.png.size();
            png = fmt::format("\"{}.png\"", name);
            preview_source = "raw";
        }
    }
    manifest << fmt::format(
                    R"({{"name":"{}","kind":"present","after_draws":{},"format":"{}","width":{},)"
                    R"("height":{},"depth":1,"level":0,"layer":0,"gpu_addr":"{:#x}",)"
                    R"("rescaled":{},"depth_encoding":0,)"
                    R"("crop":{{"x":{},"y":{},"width":{},"height":{}}},"raw":{},"png":{},)"
                    R"("preview":"{}","presentation_png":"{}"{}{}}})",
                    name, job.after_draws, raw.format ? fmt::format("{}", *raw.format) : "unknown",
                    raw.width, raw.height, raw.gpu_addr, raw.rescaled, raw.crop.x, raw.crop.y,
                    raw.crop.width, raw.crop.height, raw_file, png, preview_source,
                    PRESENTATION_PNG,
                    skipped.empty() ? std::string{} : fmt::format(R"(,"skipped":"{}")", skipped),
                    stats)
             << '\n';
    manifest << job.census;
    manifest << Summary(job, outcome) << '\n';
    manifest.flush();
    if (!manifest) {
        outcome.error = fmt::format("cannot write {}", manifest_path.string());
    }
    return outcome;
}

DebugCaptureWriter::DebugCaptureWriter(DebugCaptureLimits limits_, size_t max_queued_)
    : limits{limits_}, max_queued{max_queued_}, start{std::chrono::steady_clock::now()} {}

DebugCaptureWriter::~DebugCaptureWriter() {
    {
        std::scoped_lock lock{mutex};
        stop = true;
    }
    ready.notify_all();
    if (thread.joinable()) {
        thread.join();
    }
}

double DebugCaptureWriter::Seconds() const {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

bool DebugCaptureWriter::Enqueue(DebugCaptureJob job) {
    {
        std::scoped_lock lock{mutex};
        if (stop || queue.size() >= max_queued) {
            return false;
        }
        queue.push_back(std::move(job));
        if (!thread.joinable()) {
            thread = std::thread{[this] { Loop(); }};
        }
    }
    ready.notify_one();
    return true;
}

void DebugCaptureWriter::WaitIdle() {
    std::unique_lock lock{mutex};
    idle.wait(lock, [this] { return queue.empty() && !busy; });
}

void DebugCaptureWriter::Loop() {
    for (;;) {
        DebugCaptureJob job;
        {
            std::unique_lock lock{mutex};
            ready.wait(lock, [this] { return stop || !queue.empty(); });
            if (queue.empty()) {
                return;
            }
            job = std::move(queue.front());
            queue.pop_front();
            busy = true;
        }
        const u64 ticket = job.ticket;
        DebugCaptureOutcome outcome;
        try {
            outcome = WriteDebugCapture(
                job, limits, [ticket] { return VideoCore::Nx2Debug::CaptureLive(ticket); });
        } catch (const std::exception& exception) {
            outcome.error = fmt::format("writing the VTX-HLE capture failed: {}", exception.what());
        }
        if (outcome.aborted) {
            LOG_INFO(Render_Vulkan,
                     "[nvn] capture {} was canceled or its debug session ended; closed {}",
                     ticket, Common::FS::PathToUTF8String(job.directory));
        } else {
            LOG_INFO(Render_Vulkan, "[nvn] capture {}: {} images, {} KiB in {}{}{}", ticket,
                     outcome.images, outcome.bytes >> 10,
                     Common::FS::PathToUTF8String(job.directory),
                     outcome.truncated ? " (truncated at the size cap)" : "",
                     outcome.error.empty() ? "" : fmt::format(" failed: {}", outcome.error));
            VideoCore::Nx2Debug::FinishCapture(ticket, {.error = std::move(outcome.error)});
        }
        {
            std::scoped_lock lock{mutex};
            busy = false;
        }
        idle.notify_all();
    }
}

}
