// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

#include "common/logging.h"
#include "common/settings.h"
#include "video_core/host1x/ffmpeg.h"
#include "video_core/host1x/h264_packet.h"
#include "video_core/host1x/nx2_video_decoder.h"

extern "C" {
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#endif

#include <libswscale/swscale.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
}

namespace Tegra::Host1x {

namespace {

std::optional<NvdecCommon::VideoCodec> CodecFromMime(std::string_view mime) {
    if (mime.find("vp9") != std::string_view::npos) {
        return NvdecCommon::VideoCodec::VP9;
    }
    if (mime.find("vp8") != std::string_view::npos) {
        return NvdecCommon::VideoCodec::VP8;
    }
    if (mime.find("av01") != std::string_view::npos || mime.find("av1") != std::string_view::npos) {
        return NvdecCommon::VideoCodec::AV1;
    }
    if (mime.find("avc") != std::string_view::npos || mime.find("264") != std::string_view::npos) {
        return NvdecCommon::VideoCodec::H264;
    }
    return std::nullopt;
}

bool IsAnnexB(std::span<const u8> data) {
    return data.size() >= 4 && data[0] == 0 && data[1] == 0 &&
           (data[2] == 1 || (data[2] == 0 && data[3] == 1));
}

template <typename Visit>
void ForEachH264Nal(std::span<const u8> data, Visit&& visit) {
    if (IsAnnexB(data)) {
        size_t start = std::string_view::npos;
        for (size_t i = 0; i + 3 < data.size(); ++i) {
            if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1) {
                if (start != std::string_view::npos) {
                    const size_t end = i > start && data[i - 1] == 0 ? i - 1 : i;
                    visit(data.subspan(start, end - start));
                }
                start = i + 3;
                i += 2;
            }
        }
        if (start != std::string_view::npos && start < data.size()) {
            visit(data.subspan(start));
        }
        return;
    }
    size_t pos = 0;
    while (pos + 5 <= data.size()) {
        const u32 len = (u32{data[pos]} << 24) | (u32{data[pos + 1]} << 16) |
                        (u32{data[pos + 2]} << 8) | u32{data[pos + 3]};
        if (len == 0 || len > data.size() - pos - 4) {
            break;
        }
        visit(data.subspan(pos + 4, len));
        pos += 4 + len;
    }
}

bool IsH264(std::string_view mime, std::span<const u8> data) {
    return mime.empty() ? IsH264Stream(data) : CodecFromMime(mime) == NvdecCommon::VideoCodec::H264;
}

bool IsParameterSetNal(std::span<const u8> nal) {
    if (nal.empty()) {
        return false;
    }
    const u8 type = nal[0] & 0x1F;
    return type == 7 || type == 8;
}

std::vector<u8> UnescapeNalHead(std::span<const u8> nal) {
    std::vector<u8> out;
    out.reserve(64);
    size_t zeros = 0;
    for (size_t i = 1; i < nal.size() && out.size() < 64; ++i) {
        if (zeros >= 2 && nal[i] == 3) {
            zeros = 0;
            continue;
        }
        zeros = nal[i] == 0 ? zeros + 1 : 0;
        out.push_back(nal[i]);
    }
    return out;
}

class UeReader {
public:
    explicit UeReader(std::span<const u8> data) : m_data{data} {}

    std::optional<u32> Next() {
        u32 zeros = 0;
        while (true) {
            const auto bit = ReadBit();
            if (!bit) {
                return std::nullopt;
            }
            if (*bit) {
                break;
            }
            if (++zeros > 31) {
                return std::nullopt;
            }
        }
        u32 value = 0;
        for (u32 i = 0; i < zeros; ++i) {
            const auto bit = ReadBit();
            if (!bit) {
                return std::nullopt;
            }
            value = (value << 1) | *bit;
        }
        return ((1U << zeros) - 1U) + value;
    }

private:
    std::optional<u32> ReadBit() {
        if (m_pos >= m_data.size() * 8) {
            return std::nullopt;
        }
        const u32 bit = (m_data[m_pos / 8] >> (7 - m_pos % 8)) & 1U;
        ++m_pos;
        return bit;
    }

    std::span<const u8> m_data;
    size_t m_pos = 0;
};

std::optional<u32> ReadSpsId(std::span<const u8> nal) {
    const auto head = UnescapeNalHead(nal);
    if (head.size() <= 3) {
        return std::nullopt;
    }
    UeReader reader{std::span<const u8>{head}.subspan(3)};
    return reader.Next();
}

std::optional<std::pair<u32, u32>> ReadPpsIds(std::span<const u8> nal) {
    const auto head = UnescapeNalHead(nal);
    UeReader reader{head};
    const auto pps_id = reader.Next();
    const auto sps_id = reader.Next();
    if (!pps_id || !sps_id) {
        return std::nullopt;
    }
    return std::pair{*pps_id, *sps_id};
}

std::optional<u32> ReadSlicePpsId(std::span<const u8> nal) {
    const auto head = UnescapeNalHead(nal);
    UeReader reader{head};
    if (!reader.Next() || !reader.Next()) {
        return std::nullopt;
    }
    return reader.Next();
}

}

void CollectVideoParameterSets(std::string_view mime, std::span<const u8> data,
                               std::vector<std::vector<u8>>& sets) {
    if (!IsH264(mime, data)) {
        return;
    }
    ForEachH264Nal(data, [&](std::span<const u8> nal) {
        if (!IsParameterSetNal(nal) || nal.size() > MaxVideoParameterSetSize) {
            return;
        }
        const auto same = std::find_if(sets.begin(), sets.end(), [&](const std::vector<u8>& set) {
            return std::ranges::equal(set, nal);
        });
        if (same != sets.end()) {
            sets.erase(same);
        }
        sets.emplace_back(nal.begin(), nal.end());
        if (sets.size() > MaxVideoParameterSets) {
            sets.erase(sets.begin());
        }
    });
}

void PrependVideoParameterSets(std::string_view mime, const std::vector<std::vector<u8>>& sets,
                               std::vector<u8>& packet) {
    if (sets.empty() || !IsH264(mime, packet)) {
        return;
    }
    bool has_sps = false;
    bool has_pps = false;
    bool ids_known = true;
    size_t last_sps_end = 0;
    std::vector<u32> packet_sps_ids;
    std::vector<std::pair<u32, u32>> packet_pps_ids;
    std::optional<u32> slice_pps_id;
    ForEachH264Nal(packet, [&](std::span<const u8> nal) {
        if (nal.empty()) {
            return;
        }
        const u8 type = nal[0] & 0x1F;
        if (type == 7) {
            has_sps = true;
            last_sps_end = static_cast<size_t>(nal.data() - packet.data()) + nal.size();
            if (const auto id = ReadSpsId(nal)) {
                packet_sps_ids.push_back(*id);
            } else {
                ids_known = false;
            }
        } else if (type == 8) {
            has_pps = true;
            if (const auto ids = ReadPpsIds(nal)) {
                packet_pps_ids.push_back(*ids);
            } else {
                ids_known = false;
            }
        } else if (type >= 1 && type <= 5 && !slice_pps_id) {
            slice_pps_id = ReadSlicePpsId(nal);
        }
    });
    const bool resolve_by_id = ids_known && slice_pps_id.has_value();
    if (!resolve_by_id && has_sps && has_pps) {
        return;
    }
    std::vector<const std::vector<u8>*> add_sps;
    std::vector<const std::vector<u8>*> add_pps;
    if (resolve_by_id) {
        std::optional<u32> needed_sps_id;
        const auto in_packet = std::find_if(
            packet_pps_ids.begin(), packet_pps_ids.end(),
            [&](const std::pair<u32, u32>& ids) { return ids.first == *slice_pps_id; });
        if (in_packet != packet_pps_ids.end()) {
            needed_sps_id = in_packet->second;
        } else {
            for (auto it = sets.rbegin(); it != sets.rend(); ++it) {
                if (it->empty() || (it->front() & 0x1F) != 8) {
                    continue;
                }
                const auto ids = ReadPpsIds(*it);
                if (ids && ids->first == *slice_pps_id) {
                    add_pps.push_back(&*it);
                    needed_sps_id = ids->second;
                    break;
                }
            }
        }
        if (needed_sps_id &&
            std::ranges::find(packet_sps_ids, *needed_sps_id) == packet_sps_ids.end()) {
            for (auto it = sets.rbegin(); it != sets.rend(); ++it) {
                if (it->empty() || (it->front() & 0x1F) != 7) {
                    continue;
                }
                const auto id = ReadSpsId(*it);
                if (id && *id == *needed_sps_id) {
                    add_sps.push_back(&*it);
                    break;
                }
            }
        }
    } else {
        for (const auto& set : sets) {
            if (set.empty()) {
                continue;
            }
            const u8 type = set[0] & 0x1F;
            if (type == 7 && !has_sps) {
                add_sps.push_back(&set);
            } else if (type == 8 && !has_pps) {
                add_pps.push_back(&set);
            }
        }
    }
    const bool annex_b = IsAnnexB(packet);
    const auto append_set = [annex_b](std::vector<u8>& dst, const std::vector<u8>& set) {
        const u32 size = static_cast<u32>(set.size());
        if (annex_b) {
            dst.insert(dst.end(), {0, 0, 0, 1});
        } else {
            dst.insert(dst.end(), {static_cast<u8>(size >> 24), static_cast<u8>(size >> 16),
                                   static_cast<u8>(size >> 8), static_cast<u8>(size)});
        }
        dst.insert(dst.end(), set.begin(), set.end());
    };
    std::vector<u8> prefix;
    std::vector<u8> after_sps;
    for (const auto* set : add_sps) {
        append_set(prefix, *set);
    }
    for (const auto* set : add_pps) {
        append_set(has_sps ? after_sps : prefix, *set);
    }
    if (prefix.empty() && after_sps.empty()) {
        return;
    }
    std::vector<u8> out;
    out.reserve(prefix.size() + after_sps.size() + packet.size());
    out.insert(out.end(), prefix.begin(), prefix.end());
    out.insert(out.end(), packet.begin(), packet.begin() + static_cast<ptrdiff_t>(last_sps_end));
    out.insert(out.end(), after_sps.begin(), after_sps.end());
    out.insert(out.end(), packet.begin() + static_cast<ptrdiff_t>(last_sps_end), packet.end());
    packet = std::move(out);
}

bool CanDetectVideoKeyframe(std::string_view mime) {
    if (mime.empty()) {
        return true;
    }
    const auto codec = CodecFromMime(mime);
    return codec == NvdecCommon::VideoCodec::H264 ||
           codec == NvdecCommon::VideoCodec::VP9 ||
           codec == NvdecCommon::VideoCodec::VP8;
}

VideoRecoveryPacket ClassifyVideoRecoveryPacket(std::string_view mime, std::span<const u8> data) {
    const std::optional<NvdecCommon::VideoCodec> codec =
        mime.empty() ? (IsH264Stream(data) ? std::optional{NvdecCommon::VideoCodec::H264}
                                           : std::nullopt)
                     : CodecFromMime(mime);
    if (codec == NvdecCommon::VideoCodec::H264) {
        bool has_idr = false;
        bool has_param_set = false;
        bool has_non_idr_slice = false;
        const auto record_nal = [&](std::span<const u8> nal) {
            if (nal.empty()) {
                return;
            }
            const u8 type = nal[0] & 0x1F;
            if (type == 5) {
                has_idr = true;
            } else if (type == 7 || type == 8) {
                has_param_set = true;
            } else if (type >= 1 && type <= 4) {
                has_non_idr_slice = true;
            }
        };
        ForEachH264Nal(data, record_nal);
        if (has_idr) {
            return VideoRecoveryPacket::Keyframe;
        }
        if (has_param_set && !has_non_idr_slice) {
            return VideoRecoveryPacket::ParameterSet;
        }
        return VideoRecoveryPacket::Drop;
    }
    if (codec == NvdecCommon::VideoCodec::VP9) {
        if (data.empty()) {
            return VideoRecoveryPacket::Drop;
        }
        const u8 b = data[0];
        if ((b >> 6) != 2) {
            return VideoRecoveryPacket::Drop;
        }
        const u32 profile = ((b >> 5) & 1) | (((b >> 4) & 1) << 1);
        const u32 bit = profile == 3 ? 2 : 3;
        const bool show_existing = ((b >> bit) & 1) != 0;
        if (show_existing) {
            return VideoRecoveryPacket::Drop;
        }
        return ((b >> (bit - 1)) & 1) == 0 ? VideoRecoveryPacket::Keyframe
                                           : VideoRecoveryPacket::Drop;
    }
    if (codec == NvdecCommon::VideoCodec::VP8) {
        if (data.size() >= 10 && (data[0] & 1) == 0 && data[3] == 0x9d && data[4] == 0x01 &&
            data[5] == 0x2a) {
            return VideoRecoveryPacket::Keyframe;
        }
        return VideoRecoveryPacket::Drop;
    }
    return VideoRecoveryPacket::Drop;
}

bool IsH264Stream(std::span<const u8> data) {
    if (data.size() >= 4) {
        if (data[0] == 0 && data[1] == 0 && data[2] == 1) {
            const u8 nal_type = data[3] & 0x1F;
            if ((data[3] & 0x80) == 0 && nal_type >= 1 && nal_type <= 23) {
                return true;
            }
        }
    }
    if (data.size() >= 5) {
        if (data[0] == 0 && data[1] == 0 && data[2] == 0 && data[3] == 1) {
            const u8 nal_type = data[4] & 0x1F;
            if ((data[4] & 0x80) == 0 && nal_type >= 1 && nal_type <= 23) {
                return true;
            }
        }
        const u32 nalu_len = (static_cast<u32>(data[0]) << 24) |
                             (static_cast<u32>(data[1]) << 16) |
                             (static_cast<u32>(data[2]) << 8) |
                             static_cast<u32>(data[3]);
        if (nalu_len > 0 && nalu_len <= data.size() - 4) {
            const u8 nal_type = data[4] & 0x1F;
            if ((data[4] & 0x80) == 0 && nal_type >= 1 && nal_type <= 23) {
                return true;
            }
        }
    }
    if (data.size() >= 7) {
        if (data[0] == 1 && (data[4] & 0xFC) == 0xFC && (data[5] & 0xE0) == 0xE0 && (data[5] & 0x1F) > 0) {
            return true;
        }
    }
    return false;
}

struct Nx2VideoDecoder::Impl {
    explicit Impl(CodecBackend backend_) : backend{std::move(backend_)} {}

    const CodecBackend backend;
    std::string name;
    std::optional<FFmpeg::Decoder> decoder;
    std::optional<FFmpeg::HardwareContext> hardware;
    std::unique_ptr<FFmpeg::DecoderContext> context;
    SwsContext* scaler{};
    bool open{};
    bool on_gpu{};
    bool received{};
    H264PacketConverter h264_packets;
    std::multiset<u64> pending_pts;
    std::vector<std::pair<std::vector<u8>, u64>> gpu_packets;
    bool gpu_packets_lost{};
    std::vector<u8> packet;

    ~Impl() {
        sws_freeContext(scaler);
        context.reset();
        hardware.reset();
    }

    bool OpenGpu() {
        context = std::make_unique<FFmpeg::DecoderContext>(*decoder);
        hardware.emplace();
        on_gpu = backend.initialize_hardware(*hardware, *context, *decoder);
        return backend.open(*context, *decoder, on_gpu);
    }

    std::unique_ptr<FFmpeg::DecoderContext> OpenCpu() const {
        auto cpu = std::make_unique<FFmpeg::DecoderContext>(*decoder);
        if (!backend.open(*cpu, *decoder, false)) {
            return {};
        }
        return cpu;
    }

    void UseCpu(std::unique_ptr<FFmpeg::DecoderContext> cpu) {
        context = std::move(cpu);
        hardware.reset();
        on_gpu = false;
    }

    static bool Rejected(int ret) {
        return ret < 0 && ret != AVERROR_EOF && ret != AVERROR(EAGAIN);
    }

    int Send(const AVPacket* av_packet) const {
        const int ret = backend.send(*context, av_packet, on_gpu);
        if (Rejected(ret)) {
            LOG_ERROR(HW_GPU, "nx2 video: avcodec_send_packet error {}", ret);
        }
        return ret;
    }

    bool Replay(const AVPacket* unsent_packet, bool drain, std::vector<Nx2Picture>& pictures) {
        for (const auto& [data, pts] : gpu_packets) {
            FFmpeg::Packet replay{
                std::span<const u8>{data.data(), data.size() - AV_INPUT_BUFFER_PADDING_SIZE}};
            replay.GetPacket()->pts = static_cast<s64>(pts);
            pending_pts.insert(pts);
            if (Send(replay.GetPacket()) != 0 || !Receive(pictures)) {
                return false;
            }
        }
        if (unsent_packet) {
            pending_pts.insert(static_cast<u64>(unsent_packet->pts));
            return Send(unsent_packet) == 0 && Receive(pictures);
        }
        return !drain || (!Rejected(Send(nullptr)) && Receive(pictures));
    }

    void FallBackToCpu(const AVPacket* unsent_packet, bool drain, std::vector<Nx2Picture>& pictures) {
        auto cpu = gpu_packets_lost ? nullptr : OpenCpu();
        if (!cpu) {
            return;
        }
        auto gpu = std::exchange(context, std::move(cpu));
        auto gpu_pts = std::exchange(pending_pts, {});
        const size_t count = pictures.size();
        on_gpu = false;
        if (Replay(unsent_packet, drain, pictures)) {
            LOG_WARNING(HW_GPU, "nx2 video: host GPU decoder rejected the stream, decoding on the CPU");
            gpu.reset();
            UseCpu(std::move(context));
            return;
        }
        context = std::move(gpu);
        on_gpu = true;
        pending_pts = std::move(gpu_pts);
        pictures.resize(count);
        received = false;
    }

    bool Receive(std::vector<Nx2Picture>& pictures) {
        while (true) {
            auto [frame, failed] = backend.receive(*context, on_gpu);
            if (!frame) {
                return !failed;
            }
            const AVFrame* f = frame->GetFrame();
            const s64 stamp = f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp
                                                                         : f->pts;
            u64 pts{};
            if (stamp != AV_NOPTS_VALUE) {
                pts = static_cast<u64>(stamp);
                if (const auto it = pending_pts.find(pts); it != pending_pts.end()) {
                    pending_pts.erase(it);
                }
            } else if (!pending_pts.empty()) {
                pts = *pending_pts.begin();
                pending_pts.erase(pending_pts.begin());
            }
            pictures.push_back({static_cast<u32>(f->width), static_cast<u32>(f->height), pts,
                                std::move(frame)});
            received = true;
        }
    }
};

Nx2VideoDecoder::Nx2VideoDecoder(std::string_view mime)
    : Nx2VideoDecoder{mime, {
          .initialize_hardware = [](auto& hardware, auto& context, const auto& decoder) {
              static const bool gpu_decode = [] {
                  const char* value = std::getenv("EDEN_NX2_VIDEO_GPU");
                  return value != nullptr && value[0] == '1';
              }();
              return gpu_decode && hardware.InitializeForDecoder(context, decoder);
          },
          .open = [](auto& context, const auto& decoder, bool) { return context.OpenContext(decoder); },
          .send = [](auto& context, const AVPacket* packet, bool) {
              return avcodec_send_packet(context.GetCodecContext(), packet);
          },
          .receive = [](auto& context, bool) {
              auto frame = context.ReceiveFrame();
              return ReceiveResult{std::move(frame), context.ReceiveFailed()};
          },
      }} {}

Nx2VideoDecoder::Nx2VideoDecoder(std::string_view mime, CodecBackend backend)
    : impl{std::make_unique<Impl>(std::move(backend))} {
    impl->name = std::string{mime};
    const auto codec = CodecFromMime(mime);
    if (!codec) {
        LOG_ERROR(HW_GPU, "nx2 video: no decoder for codec \"{}\"", mime);
        return;
    }
    impl->decoder.emplace(*codec);
    if (impl->decoder->GetCodec() == nullptr) {
        LOG_ERROR(HW_GPU, "nx2 video: FFmpeg has no decoder for \"{}\"", mime);
        return;
    }
    if (Settings::values.nvdec_emulation.GetValue() == Settings::NvdecEmulation::Gpu) {
        impl->open = impl->OpenGpu();
    }
    if (!impl->open) {
        if (impl->on_gpu) {
            LOG_WARNING(HW_GPU, "nx2 video: host GPU decoder failed to open, decoding on the CPU");
        }
        impl->UseCpu(impl->OpenCpu());
        impl->open = impl->context != nullptr;
    }
    LOG_INFO(HW_GPU, "nx2 video: decoder for \"{}\" {}", mime, impl->open ? "open" : "failed to open");
}

Nx2VideoDecoder::~Nx2VideoDecoder() = default;

bool Nx2VideoDecoder::IsOpen() const {
    return impl->open;
}

const std::string& Nx2VideoDecoder::Name() const {
    return impl->name;
}

void Nx2VideoDecoder::Decode(std::span<const u8> data, u64 pts, std::vector<Nx2Picture>& pictures) {
    if (!impl->open || data.empty()) {
        return;
    }
    impl->packet.assign(data.size() + AV_INPUT_BUFFER_PADDING_SIZE, 0);
    std::memcpy(impl->packet.data(), data.data(), data.size());

    if (impl->name.find("avc") != std::string::npos || impl->name.find("264") != std::string::npos) {
        impl->h264_packets.Convert(std::span<u8>{impl->packet.data(), data.size()});
    }

    FFmpeg::Packet packet{std::span<const u8>{impl->packet.data(), data.size()}};
    packet.GetPacket()->pts = static_cast<s64>(pts);
    const bool waiting = impl->on_gpu && !impl->received;
    const int ret = impl->Send(packet.GetPacket());
    if (ret == 0) {
        if (impl->pending_pts.size() >= 64) {
            impl->pending_pts.erase(impl->pending_pts.begin());
        }
        impl->pending_pts.insert(pts);
        if (waiting && impl->gpu_packets.size() == 64) {
            impl->gpu_packets.clear();
            impl->gpu_packets_lost = true;
        } else if (waiting && !impl->gpu_packets_lost) {
            impl->gpu_packets.emplace_back(impl->packet, pts);
        }
    }
    const bool receive_ok = impl->Receive(pictures);
    if (impl->on_gpu && !impl->received && (Impl::Rejected(ret) || !receive_ok)) {
        impl->FallBackToCpu(ret == 0 ? nullptr : packet.GetPacket(), false, pictures);
    }
    if (impl->received || !impl->on_gpu) {
        impl->gpu_packets.clear();
    }
}

void Nx2VideoDecoder::Drain(std::vector<Nx2Picture>& pictures) {
    if (!impl->open) {
        return;
    }
    const int ret = impl->Send(nullptr);
    const bool receive_ok = impl->Receive(pictures);
    if (impl->on_gpu && !impl->received && (Impl::Rejected(ret) || !receive_ok)) {
        impl->FallBackToCpu(nullptr, true, pictures);
    }
    Reset();
}

void Nx2VideoDecoder::Reset() {
    if (impl->open) {
        avcodec_flush_buffers(impl->context->GetCodecContext());
    }
    impl->pending_pts.clear();
    impl->gpu_packets.clear();
    impl->gpu_packets_lost = false;
    impl->received = false;
}

void Nx2VideoDecoder::Render(const Nx2Picture& picture, Nx2PictureFormat format, u32 width,
                             u32 height, u64 pitch, u64 chroma_offset, std::span<u8> out) {
    const AVFrame* f = picture.frame->GetFrame();
    const u64 needed = format == Nx2PictureFormat::Nv12
                           ? chroma_offset + pitch * ((u64{height} + 1) / 2)
                           : pitch * height;
    if (width == 0 || height == 0 || out.size() < needed) {
        return;
    }
    const AVPixelFormat target = format == Nx2PictureFormat::Nv12    ? AV_PIX_FMT_NV12
                                 : format == Nx2PictureFormat::Rgba8 ? AV_PIX_FMT_RGBA
                                                                     : AV_PIX_FMT_BGRA;
    if (target == AV_PIX_FMT_NV12 && f->format == AV_PIX_FMT_NV12 &&
        static_cast<u32>(f->width) == width && static_cast<u32>(f->height) == height) {
        for (u32 y = 0; y < height; ++y) {
            std::memcpy(out.data() + y * pitch, f->data[0] + y * f->linesize[0], width);
        }
        for (u32 y = 0; y < (height + 1) / 2; ++y) {
            std::memcpy(out.data() + chroma_offset + y * pitch, f->data[1] + y * f->linesize[1],
                        width);
        }
        return;
    }
    impl->scaler = sws_getCachedContext(impl->scaler, f->width, f->height,
                                        static_cast<AVPixelFormat>(f->format),
                                        static_cast<int>(width), static_cast<int>(height), target,
                                        SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (impl->scaler == nullptr) {
        LOG_ERROR(HW_GPU, "nx2 video: cannot convert {} to {}",
                  av_get_pix_fmt_name(static_cast<AVPixelFormat>(f->format)),
                  av_get_pix_fmt_name(target));
        return;
    }
    if (format != Nx2PictureFormat::Nv12) {
        int space = SWS_CS_ITU601;
        if (f->colorspace == AVCOL_SPC_BT709 ||
            (f->colorspace == AVCOL_SPC_UNSPECIFIED && f->height >= 720)) {
            space = SWS_CS_ITU709;
        } else if (f->colorspace == AVCOL_SPC_BT2020_NCL || f->colorspace == AVCOL_SPC_BT2020_CL) {
            space = SWS_CS_BT2020;
        }
        const int* coefficients = sws_getCoefficients(space);
        sws_setColorspaceDetails(impl->scaler, coefficients, f->color_range == AVCOL_RANGE_JPEG,
                                 coefficients, 1, 0, 1 << 16, 1 << 16);
    }
    std::array<u8*, 4> planes{out.data(), nullptr, nullptr, nullptr};
    std::array<int, 4> strides{static_cast<int>(pitch), 0, 0, 0};
    if (format == Nx2PictureFormat::Nv12) {
        planes[1] = out.data() + chroma_offset;
        strides[1] = static_cast<int>(pitch);
    }
    sws_scale(impl->scaler, f->data, f->linesize, 0, f->height, planes.data(), strides.data());
}

}
