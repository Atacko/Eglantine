// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/file_sys/music_extract.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <tuple>
#include <vector>

#include <fmt/format.h>

#include "common/cityhash.h"
#include "common/fs/fs_util.h"
#include "common/fs/path_util.h"
#include "common/logging.h"
#include "core/file_sys/extraction_boundary.h"
#include "core/file_sys/nup_container.h"
#include "core/file_sys/nup_writer.h"
#include "core/file_sys/vfs/vfs_real.h"

#include <opus.h>
#include <opus_multistream.h>

namespace FileSys::Music {

namespace {

constexpr std::array MusicPrefixes{"BGM_", "Dm_", "ExampleMelody_"};

struct Entry {
    std::string name;
    VirtualFile file;
};

struct Collected {
    std::vector<Entry> entries;
    std::string game_title;
    std::vector<u8> icon;
};

std::string Lower(std::string_view value) {
    std::string out{value};
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool EndsWithCI(std::string_view value, std::string_view suffix) {
    return value.size() >= suffix.size() &&
           Lower(value.substr(value.size() - suffix.size())) == Lower(suffix);
}

bool IsNupPath(const std::string& path) {
    return EndsWithCI(path, ".nup");
}

bool IsMusicName(const std::string& name) {
    if (!EndsWithCI(name, ".bwav")) {
        return false;
    }
    return std::any_of(MusicPrefixes.begin(), MusicPrefixes.end(),
                       [&name](std::string_view prefix) {
                           return Lower(name).starts_with(Lower(prefix));
                       });
}

VirtualDir FindSubdirCI(const VirtualDir& dir, std::string_view name) {
    if (dir == nullptr) {
        return nullptr;
    }
    if (const auto exact = dir->GetSubdirectory(std::string{name}); exact != nullptr) {
        return exact;
    }
    const auto lower = Lower(name);
    for (const auto& sub : dir->GetSubdirectories()) {
        if (Lower(sub->GetName()) == lower) {
            return sub;
        }
    }
    return nullptr;
}


std::optional<std::filesystem::path> FindChildCI(const std::filesystem::path& parent,
                                                 std::string_view name) {
    std::error_code ec;
    if (!std::filesystem::is_directory(parent, ec)) {
        return std::nullopt;
    }
    const auto lower = Lower(name);
    const std::filesystem::directory_iterator end{};
    for (auto it = std::filesystem::directory_iterator(parent, ec); !ec && it != end;
         it.increment(ec)) {
        std::error_code dir_ec;
        if (it->is_directory(dir_ec) && !dir_ec &&
            Lower(Common::FS::PathToUTF8String(it->path().filename())) == lower) {
            return it->path();
        }
    }
    return std::nullopt;
}

std::optional<std::filesystem::path> StreamDirOfRomfs(const std::filesystem::path& romfs) {
    const auto sound = FindChildCI(romfs, "Sound");
    if (!sound) {
        return std::nullopt;
    }
    const auto resource = FindChildCI(*sound, "Resource");
    if (!resource) {
        return std::nullopt;
    }
    return FindChildCI(*resource, "Stream");
}

void CollectFromStreamDir(const VirtualDir& stream_dir, std::map<std::string, Entry>& out) {
    if (stream_dir == nullptr) {
        return;
    }
    for (const auto& file : stream_dir->GetFiles()) {
        if (IsMusicName(file->GetName())) {
            out.insert_or_assign(file->GetName(), Entry{file->GetName(), file});
        }
    }
}

bool CollectLoose(const std::filesystem::path& dump_root, RealVfsFilesystem& vfs,
                  const std::string& program_index, Collected& collected, std::string& error) {
    std::vector<std::filesystem::path> romfs_dirs;
    const auto append_romfs = [&](const std::filesystem::path& storage) {
        auto program = std::optional{storage};
        if (const auto programs = FindChildCI(storage, "program")) {
            program = FindChildCI(*programs, program_index);
        }
        if (program) {
            if (const auto romfs = FindChildCI(*program, "romfs")) {
                romfs_dirs.push_back(*romfs);
            }
        }
    };
    append_romfs(FindChildCI(dump_root, "base").value_or(dump_root));
    std::vector<std::pair<u64, std::filesystem::path>> updates;
    if (const auto updates_dir = FindChildCI(dump_root, "updates")) {
        std::error_code ec;
        const std::filesystem::directory_iterator end{};
        for (auto it = std::filesystem::directory_iterator(*updates_dir, ec); !ec && it != end;
             it.increment(ec)) {
            u64 version{};
            const auto name = Common::FS::PathToUTF8String(it->path().filename());
            const auto [ptr, err] =
                std::from_chars(name.data(), name.data() + name.size(), version);
            std::error_code dir_ec;
            if (err != std::errc{} || ptr != name.data() + name.size() ||
                !it->is_directory(dir_ec) || dir_ec) {
                continue;
            }
            updates.emplace_back(version, it->path());
        }
        if (ec) {
            error = fmt::format("cannot list {}: {}", Common::FS::PathToUTF8String(*updates_dir),
                                ec.message());
            return false;
        }
    }
    std::sort(updates.begin(), updates.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& update : updates) {
        append_romfs(update.second);
    }
    if (romfs_dirs.empty()) {
        error = "no romfs in the dump";
        return false;
    }

    std::map<std::string, Entry> merged;
    for (const auto& romfs : romfs_dirs) {
        if (const auto stream = StreamDirOfRomfs(romfs)) {
            CollectFromStreamDir(vfs.OpenDirectory(Common::FS::PathToUTF8String(*stream)),
                                 merged);
        }
    }
    collected.entries.reserve(merged.size());
    for (auto& [name, entry] : merged) {
        collected.entries.push_back(std::move(entry));
    }
    const auto probed = Nup::ProbeMetadata(dump_root);
    collected.game_title = !probed.title_name.empty()
                               ? probed.title_name
                               : Common::FS::PathToUTF8String(dump_root.filename());
    collected.icon = probed.icon;
    return true;
}


bool CollectNup(const std::string& game_path, RealVfsFilesystem& vfs, Collected& collected,
                std::string& error) {
    const auto file = vfs.OpenFile(game_path);
    if (file == nullptr || !NupContainer::IsNupFile(file)) {
        error = "not a NUP archive";
        return false;
    }
    NupContainer container{file};
    if (container.GetStatus() != Loader::ResultStatus::Success) {
        error = fmt::format("NUP container error {} ({})",
                            static_cast<int>(container.GetStatus()),
                            Loader::GetResultStatusString(container.GetStatus()));
        return false;
    }
    if (container.GetPackages().empty()) {
        error = "NUP container has no packages";
        return false;
    }

    VirtualDir merged;
    if (const auto base = container.FindBasePackage()) {
        merged = container.GetRomFSDir(*base);
    }
    if (const auto update = container.FindBestUpdatePackage()) {
        const auto update_romfs = container.GetRomFSDir(*update);
        if (merged != nullptr && update_romfs != nullptr) {
            merged = NupContainer::MergeShadowDirs(merged, update_romfs);
        } else if (update_romfs != nullptr) {
            merged = update_romfs;
        }
    }
    if (merged == nullptr) {
        error = "NUP container has no RomFS";
        return false;
    }

    const auto sound = FindSubdirCI(merged, "Sound");
    const auto resource = FindSubdirCI(sound, "Resource");
    const auto stream = FindSubdirCI(resource, "Stream");
    if (stream == nullptr) {
        return true;
    }
    std::map<std::string, Entry> merged_files;
    CollectFromStreamDir(stream, merged_files);
    collected.entries.reserve(merged_files.size());
    for (auto& [name, entry] : merged_files) {
        collected.entries.push_back(std::move(entry));
    }
    for (const auto& package : container.GetPackages()) {
        if (!package.title_name.empty()) {
            collected.game_title = package.title_name;
            break;
        }
    }
    if (collected.game_title.empty()) {
        collected.game_title = std::string{Common::FS::GetFilename(game_path)};
    }
    if (const auto base = container.FindBasePackage()) {
        collected.icon = container.GetPackages()[*base].icon;
    }
    if (collected.icon.empty()) {
        for (const auto& package : container.GetPackages()) {
            if (!package.icon.empty()) {
                collected.icon = package.icon;
                break;
            }
        }
    }
    return true;
}

bool Collect(const std::string& game_path, RealVfsFilesystem& vfs, Collected& collected,
             std::string& error) {
    if (IsNupPath(game_path)) {
        return CollectNup(game_path, vfs, collected, error);
    }
    const auto source = TryPathFromUtf8(game_path);
    if (!source) {
        error = "invalid source path";
        return false;
    }
    const auto& path = *source;
    const auto root = Nup::DumpRootFromMain(path);
    if (!root) {
        error = "not a NUP archive or a loose dump";
        return false;
    }
    const auto exefs = Lower(Common::FS::PathToUTF8String(path.filename())) == "exefs"
                           ? path
                           : path.parent_path();
    const auto program = exefs.parent_path();
    const auto index = Lower(Common::FS::PathToUTF8String(program.parent_path().filename())) ==
                               "program"
                           ? Common::FS::PathToUTF8String(program.filename())
                           : "0";
    return CollectLoose(*root, vfs, index, collected, error);
}


struct NameParts {
    std::vector<std::string> tokens;
    bool demo{};
};

NameParts ParseName(const std::string& entry_name) {
    const std::string stem =
        EndsWithCI(entry_name, ".bwav") ? entry_name.substr(0, entry_name.size() - 5) : entry_name;
    NameParts parts;
    std::size_t start = 0;
    bool real = false;
    for (std::size_t i = 0; i <= stem.size(); ++i) {
        if (i != stem.size() && stem[i] != '_') {
            continue;
        }
        if (i > start) {
            const std::string_view token = std::string_view{stem}.substr(start, i - start);
            const std::string head = Lower(token);
            if (real || (head != "bgm" && head != "dm" && head != "examplemelody")) {
                real = true;
                parts.tokens.emplace_back(token);
            } else if (head == "dm") {
                parts.demo = true;
            }
        }
        start = i + 1;
    }
    return parts;
}

Kind KindOf(const std::string& name) {
    const std::string stem = EndsWithCI(name, ".bwav") ? name.substr(0, name.size() - 5) : name;
    const NameParts parts = ParseName(name);
    if (parts.demo && !parts.tokens.empty() && Lower(parts.tokens.front()) == "title") {
        return Kind::Title;
    }
    for (const std::string_view marker : {"_Close_", "_Far_", "_Noise", "_Pad", "_Vocal_", "_FL"}) {
        if (stem.find(marker) != std::string::npos) {
            return Kind::Stems;
        }
    }
    static constexpr std::array SegmentMarkers{
        "_Intro",  "_Loop", "_Jingle", "_Outro", "_OneShot", "_Prerace",
    };
    for (const std::string_view marker : SegmentMarkers) {
        if (stem.find(marker) != std::string::npos) {
            return Kind::Segments;
        }
    }
    if (stem.size() >= 2 && stem.back() >= 'A' && stem.back() <= 'C' &&
        stem[stem.size() - 2] == '_') {
        return Kind::Segments;
    }
    if (parts.demo) {
        return Kind::Cutscene;
    }
    return Kind::Bgm;
}

constexpr std::array<std::string_view, KindCount> KindFolders{
    "Music", "Cutscenes", "Title", "Segments", "Stems",
};

bool SafeComponent(std::string_view name) {
    return !name.empty() && name != "." && name != ".." &&
           name.find('/') == std::string_view::npos &&
           name.find('\\') == std::string_view::npos;
}

bool SafeOutputPath(const std::string& folder, const std::string& file_name) {
    if (!SafeComponent(file_name)) {
        return false;
    }
    std::size_t start = 0;
    for (std::size_t i = 0; i <= folder.size(); ++i) {
        if (i != folder.size() && folder[i] != '/') {
            continue;
        }
        if (i > start && !SafeComponent(std::string_view{folder}.substr(start, i - start))) {
            return false;
        }
        start = i + 1;
    }
    return true;
}

bool FolderHasSymlink(const std::filesystem::path& out_dir,
                      const std::filesystem::path& folder,
                      std::set<std::filesystem::path>& clean_folders) {
    if (clean_folders.contains(folder)) {
        return false;
    }
    auto path = out_dir;
    for (const auto& component : folder) {
        path /= component;
        std::error_code ec;
        const auto status = std::filesystem::symlink_status(path, ec);
        if (std::filesystem::is_symlink(status) ||
            (ec && ec != std::errc::no_such_file_or_directory)) {
            return true;
        }
    }
    clean_folders.insert(folder);
    return false;
}


constexpr std::size_t ChannelBlockSize = 0x4C;
constexpr u16 CodecPcm16 = 0;
constexpr u16 CodecDsp = 1;
constexpr u16 CodecNxOpus = 2;

constexpr u64 kMaxPcmBytes = 1ull << 30;

struct BwavChannel {
    u16 codec{};
    s32 sample_rate{};
    s32 num_samples{};
    std::array<s16, 16> coefs{};
    u32 data_start{};
    s32 loop_end{-1};
    s32 loop_start{};
    s16 hist1{};
    s16 hist2{};
};

struct BwavInfo {
    u16 channels{};
    u32 interleave{};
    std::vector<BwavChannel> channel;
};

u16 Read16(std::span<const u8> data, std::size_t offset) {
    if (offset + 2 > data.size()) {
        return 0;
    }
    u16 value;
    std::memcpy(&value, data.data() + offset, sizeof(value));
    return value;
}

s32 ReadS32(std::span<const u8> data, std::size_t offset) {
    if (offset + 4 > data.size()) {
        return 0;
    }
    s32 value;
    std::memcpy(&value, data.data() + offset, sizeof(value));
    return value;
}

u32 ReadU32(std::span<const u8> data, std::size_t offset) {
    return static_cast<u32>(ReadS32(data, offset));
}

bool ParseBwav(std::span<const u8> data, BwavInfo& info, std::string& note) {
    if (data.size() < 0x10) {
        note = "truncated header";
        return false;
    }
    if (std::memcmp(data.data(), "BWAV", 4) != 0) {
        note = "missing BWAV magic";
        return false;
    }
    info.channels = Read16(data, 0x0e);
    if (info.channels == 0 || info.channels > 8) {
        note = fmt::format("bad channel count {}", info.channels);
        return false;
    }
    info.channel.resize(info.channels);
    for (u16 ch = 0; ch < info.channels; ++ch) {
        const std::size_t base = 0x10 + ChannelBlockSize * ch;
        if (base + ChannelBlockSize > data.size()) {
            note = "truncated channel block";
            return false;
        }
        BwavChannel& channel = info.channel[ch];
        channel.codec = Read16(data, base + 0x00);
        channel.sample_rate = ReadS32(data, base + 0x04);
        channel.num_samples = ReadS32(data, base + 0x0c);
        channel.data_start = ReadU32(data, base + 0x34);
        channel.loop_end = ReadS32(data, base + 0x3c);
        channel.loop_start = ReadS32(data, base + 0x40);
        channel.hist1 = static_cast<s16>(Read16(data, base + 0x46));
        channel.hist2 = static_cast<s16>(Read16(data, base + 0x48));
        for (std::size_t i = 0; i < channel.coefs.size(); ++i) {
            channel.coefs[i] = static_cast<s16>(Read16(data, base + 0x10 + i * 2));
        }
        if (channel.codec != CodecPcm16 && channel.codec != CodecDsp &&
            channel.codec != CodecNxOpus) {
            note = fmt::format("unknown codec {}", channel.codec);
            return false;
        }
        if (channel.sample_rate <= 0 || channel.num_samples < 0) {
            note = "bad rate or sample count";
            return false;
        }
    }
    if (info.channels > 1) {
        const u32 second_channel = ReadU32(data, 0x8C);
        info.interleave = second_channel > info.channel[0].data_start
                              ? second_channel - info.channel[0].data_start
                              : 0;
    }
    return true;
}

s16 Clamp16(s32 sample) {
    return static_cast<s16>(std::clamp(sample, -0x8000, 0x7FFF));
}

std::size_t InterleavedOffset(u16 channels, u32 interleave, u16 channel,
                              std::size_t byte_in_channel) {
    if (interleave == 0 || channels <= 1) {
        return byte_in_channel;
    }
    const std::size_t block = byte_in_channel / interleave;
    const std::size_t within = byte_in_channel % interleave;
    return block * interleave * channels + static_cast<std::size_t>(channel) * interleave +
           within;
}

void DecodeDspChannel(std::span<const u8> data, const BwavChannel& channel, u32 base_start,
                      u16 channel_index, u16 channels, u32 interleave, std::span<s16> out) {
    s32 hist1 = channel.hist1;
    s32 hist2 = channel.hist2;
    std::size_t done = 0;
    while (done < out.size()) {
        const std::size_t offset =
            base_start +
            InterleavedOffset(channels, interleave, channel_index, (done / 14) * 8);
        if (offset + 8 > data.size()) {
            break;
        }
        const u8 header = data[offset];
        const s32 scale = 1 << (header & 0xf);
        u32 coef_index = (header >> 4) & 0xf;
        if (coef_index > 7) {
            coef_index = 7;
        }
        const s32 coef1 = channel.coefs[coef_index * 2 + 0];
        const s32 coef2 = channel.coefs[coef_index * 2 + 1];
        for (std::size_t i = 0; i < 7 && done < out.size(); ++i) {
            const u8 nibbles = data[offset + 1 + i];
            for (const u8 nibble : {u8(nibbles >> 4), u8(nibbles & 0xf)}) {
                if (done >= out.size()) {
                    break;
                }
                const s32 code = nibble < 8 ? nibble : nibble - 16;
                const s64 prediction = (s64{code} * scale << 11) + 1024 +
                                       s64{coef1} * hist1 + s64{coef2} * hist2;
                const s16 sample = Clamp16(static_cast<s32>(prediction >> 11));
                out[done++] = sample;
                hist2 = hist1;
                hist1 = sample;
            }
        }
    }
    std::fill(out.begin() + done, out.end(), s16{});
}

void DecodePcm16Channel(std::span<const u8> data, const BwavChannel& channel, u32 base_start,
                        u16 channel_index, u16 channels, u32 interleave, std::span<s16> out) {
    std::size_t done = 0;
    while (done < out.size()) {
        const std::size_t offset =
            base_start + InterleavedOffset(channels, interleave, channel_index, done * 2);
        if (offset + 2 > data.size()) {
            break;
        }
        u16 value;
        std::memcpy(&value, data.data() + offset, sizeof(value));
        out[done++] = static_cast<s16>(value);
    }
    std::fill(out.begin() + done, out.end(), s16{});
}


struct NxOpusStream {
    u16 channels{};
    u32 sample_rate{};
    u32 data_start{};
    u32 data_size{};
    u16 skip{};
};

u32 ReadU32BE(std::span<const u8> data, std::size_t offset) {
    if (offset + 4 > data.size()) {
        return 0;
    }
    return (u32{data[offset]} << 24) | (u32{data[offset + 1]} << 16) |
           (u32{data[offset + 2]} << 8) | u32{data[offset + 3]};
}

bool ParseNxOpus(std::span<const u8> data, u32 stream_start, NxOpusStream& stream,
                 std::string& note) {
    const std::size_t start = static_cast<std::size_t>(stream_start);
    if (start + 0x28 > data.size()) {
        note = "NXOpus header out of range";
        return false;
    }
    if (ReadU32(data, start + 0x00) != 0x80000001) {
        note = "NXOpus: missing basic info chunk";
        return false;
    }
    stream.channels = data[start + 0x09];
    stream.sample_rate = ReadU32(data, start + 0x0c);
    const u32 data_offset = ReadU32(data, start + 0x10);
    stream.skip = Read16(data, start + 0x1c);
    if (stream.channels == 0 || stream.channels > 8) {
        note = fmt::format("NXOpus: bad channel count {}", stream.channels);
        return false;
    }
    if (stream.sample_rate != 48000) {
        stream.sample_rate = 48000;
    }
    const std::size_t data_chunk = start + static_cast<std::size_t>(data_offset);
    if (data_offset == 0 || data_chunk + 8 > data.size() ||
        ReadU32(data, data_chunk) != 0x80000004) {
        note = "NXOpus: missing data info chunk";
        return false;
    }
    stream.data_start = static_cast<u32>(data_chunk + 8);
    stream.data_size = ReadU32(data, data_chunk + 4);
    if (static_cast<std::size_t>(stream.data_start) + stream.data_size > data.size()) {
        note = "NXOpus: packet data out of range";
        return false;
    }
    return true;
}

bool DecodeNxOpus(std::span<const u8> data, const NxOpusStream& stream, std::span<s16> out,
                 std::string& note) {
    int opus_error = OPUS_OK;
    std::unique_ptr<OpusDecoder, decltype(&opus_decoder_destroy)> decoder{
        opus_decoder_create(stream.sample_rate, stream.channels, &opus_error),
        &opus_decoder_destroy};
    if (!decoder || opus_error != OPUS_OK) {
        note = "NXOpus: decoder init failed";
        return false;
    }
    constexpr int kMaxPacketSamples = 5760;
    std::vector<s16> packet_pcm(static_cast<std::size_t>(kMaxPacketSamples) * stream.channels);
    std::size_t pos = stream.data_start;
    const std::size_t end = pos + stream.data_size;
    std::size_t produced = 0;
    std::size_t skipped = 0;
    while (pos + 8 <= end && produced < out.size()) {
        const u32 size = ReadU32BE(data, pos);
        pos += 8;
        if (pos + size > end) {
            note = "NXOpus: truncated packet";
            break;
        }
        const int decoded = opus_decode(decoder.get(), data.data() + pos,
                                        static_cast<opus_int32>(size), packet_pcm.data(),
                                        kMaxPacketSamples, 0);
        pos += size;
        if (decoded < 0) {
            note = fmt::format("NXOpus: decode error {}", decoded);
            break;
        }
        for (int i = 0; i < decoded * stream.channels && produced < out.size(); ++i) {
            if (skipped < stream.skip) {
                ++skipped;
                continue;
            }
            out[produced++] = packet_pcm[i];
        }
    }
    std::fill(out.begin() + produced, out.end(), s16{});
    return true;
}

struct DecodedTrack {
    std::vector<s16> pcm;
    u32 sample_rate{};
    u16 channels{};
    s64 loop_start{};
    s64 loop_end{-1};
};

bool DecodeBwav(std::span<const u8> data, DecodedTrack& out, std::string& note) {
    BwavInfo info;
    if (!ParseBwav(data, info, note)) {
        return false;
    }
    const s32 num_samples = info.channel[0].num_samples;
    if (num_samples == 0) {
        note = "no samples";
        return false;
    }
    u64 needed = 0;
    for (const BwavChannel& channel : info.channel) {
        if (channel.codec == CodecPcm16) {
            needed += static_cast<u64>(num_samples) * 2;
        } else if (channel.codec == CodecDsp) {
            needed += (static_cast<u64>(num_samples) + 13) / 14 * 8;
        }
    }
    if (static_cast<u64>(num_samples) * info.channels * 2 > kMaxPcmBytes ||
        needed > data.size()) {
        note = "declared sample count exceeds the stream data";
        return false;
    }
    out.sample_rate = static_cast<u32>(info.channel[0].sample_rate);
    out.channels = info.channels;
    out.pcm.assign(static_cast<std::size_t>(num_samples) * info.channels, 0);
    const u32 base_start = info.channel[0].data_start;
    u16 track_channel = 0;
    for (u16 ch = 0; ch < info.channels; ++ch) {
        const BwavChannel& channel = info.channel[ch];
        if (track_channel >= info.channels) {
            note = "NXOpus layers exceed the channel count";
            return false;
        }
        std::vector<s16> channel_pcm;
        if (channel.codec == CodecNxOpus) {
            NxOpusStream stream;
            if (!ParseNxOpus(data, channel.data_start, stream, note)) {
                return false;
            }
            if (track_channel + stream.channels > info.channels) {
                note = "NXOpus layers exceed the channel count";
                return false;
            }
            channel_pcm.assign(static_cast<std::size_t>(num_samples) * stream.channels, 0);
            if (!DecodeNxOpus(data, stream, channel_pcm, note)) {
                return false;
            }
            for (std::size_t i = 0; i < static_cast<std::size_t>(num_samples); ++i) {
                for (u16 sub = 0; sub < stream.channels; ++sub) {
                    out.pcm[i * info.channels + track_channel + sub] =
                        channel_pcm[i * stream.channels + sub];
                }
            }
            track_channel += stream.channels;
            continue;
        }
        if (base_start >= data.size()) {
            note = fmt::format("channel {} data out of range", ch);
            return false;
        }
        channel_pcm.assign(static_cast<std::size_t>(num_samples), 0);
        if (channel.codec == CodecPcm16) {
            DecodePcm16Channel(data, channel, base_start, ch, info.channels, info.interleave,
                               channel_pcm);
        } else {
            DecodeDspChannel(data, channel, base_start, ch, info.channels, info.interleave,
                             channel_pcm);
        }
        for (std::size_t i = 0; i < channel_pcm.size(); ++i) {
            out.pcm[i * info.channels + track_channel] = channel_pcm[i];
        }
        ++track_channel;
    }
    out.loop_start = info.channel[0].loop_start;
    out.loop_end = info.channel[0].loop_end;
    return true;
}


bool IsAllDigits(std::string_view value) {
    return !value.empty() &&
           std::all_of(value.begin(), value.end(), [](unsigned char c) {
               return std::isdigit(c) != 0;
           });
}

struct CleanName {
    std::string folder;
    std::string title;
    std::string cue;
};

CleanName CleanNameFor(const std::string& entry_name) {
    std::vector<std::string> tokens = ParseName(entry_name).tokens;
    CleanName clean;
    if (tokens.size() >= 2 && IsAllDigits(tokens.back())) {
        clean.cue = tokens.back();
        tokens.pop_back();
    }
    if (tokens.empty()) {
        clean.title = EndsWithCI(entry_name, ".bwav")
                          ? entry_name.substr(0, entry_name.size() - 5)
                          : entry_name;
        return clean;
    }
    if (tokens.size() == 1) {
        clean.title = tokens[0];
        return clean;
    }
    clean.folder = tokens[0];
    for (std::size_t i = 1; i < tokens.size(); ++i) {
        if (!clean.title.empty()) {
            clean.title += ' ';
        }
        clean.title += tokens[i];
    }
    return clean;
}

struct TrackTags {
    std::string title;
    std::string artist;
    std::string album;
    std::span<const u8> cover{};
    std::string_view cover_mime{};
};

void ImageInfo(std::span<const u8> data, std::string_view& mime, u32& width, u32& height) {
    mime = {};
    width = height = 0;
    if (data.size() >= 24 && data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' &&
        data[3] == 'G') {
        width = (u32{data[16]} << 24) | (u32{data[17]} << 16) | (u32{data[18]} << 8) |
                u32{data[19]};
        height = (u32{data[20]} << 24) | (u32{data[21]} << 16) | (u32{data[22]} << 8) |
                 u32{data[23]};
        mime = "image/png";
        return;
    }
    if (data.size() >= 4 && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF) {
        std::size_t at = 2;
        while (at + 4 < data.size()) {
            if (data[at] != 0xFF) {
                ++at;
                continue;
            }
            const u8 marker = data[at + 1];
            const u32 length = (u32{data[at + 2]} << 8) | u32{data[at + 3]};
            const bool start_of_frame = (marker >= 0xC0 && marker <= 0xCF) &&
                                        marker != 0xC4 && marker != 0xC8 && marker != 0xCC;
            if (start_of_frame && at + 9 < data.size()) {
                height = (u32{data[at + 5]} << 8) | u32{data[at + 6]};
                width = (u32{data[at + 7]} << 8) | u32{data[at + 8]};
                mime = "image/jpeg";
                return;
            }
            at += 2 + length;
        }
    }
}

void PutSynchsafe(std::string& out, u32 value) {
    out.push_back(static_cast<char>((value >> 21) & 0x7F));
    out.push_back(static_cast<char>((value >> 14) & 0x7F));
    out.push_back(static_cast<char>((value >> 7) & 0x7F));
    out.push_back(static_cast<char>(value & 0x7F));
}

void PutId3TextFrame(std::string& out, std::string_view id, std::string_view text) {
    std::string payload;
    payload.push_back('\x03');
    payload.append(text);
    payload.push_back('\0');
    out.append(id);
    PutSynchsafe(out, static_cast<u32>(payload.size()));
    out.push_back('\0');
    out.push_back('\0');
    out.append(payload);
}

std::string MakeId3v2(const TrackTags& tags) {
    std::string frames;
    if (!tags.title.empty()) {
        PutId3TextFrame(frames, "TIT2", tags.title);
    }
    if (!tags.artist.empty()) {
        PutId3TextFrame(frames, "TPE1", tags.artist);
    }
    if (!tags.album.empty()) {
        PutId3TextFrame(frames, "TALB", tags.album);
    }
    if (!tags.cover.empty() && !tags.cover_mime.empty()) {
        std::string payload;
        payload.push_back('\x03');
        payload.append(tags.cover_mime);
        payload.push_back('\0');
        payload.push_back('\x03');
        payload.push_back('\0');
        payload.append(reinterpret_cast<const char*>(tags.cover.data()), tags.cover.size());
        frames.append("APIC");
        PutSynchsafe(frames, static_cast<u32>(payload.size()));
        frames.push_back('\0');
        frames.push_back('\0');
        frames.append(payload);
    }
    std::string out = "ID3";
    out.push_back('\x04');
    out.push_back('\x00');
    out.push_back('\x00');
    PutSynchsafe(out, static_cast<u32>(frames.size()));
    out.append(frames);
    return out;
}


bool WriteWav(const std::filesystem::path& path, const DecodedTrack& track,
              const TrackTags& tags) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return false;
    }
    const std::string id3 = MakeId3v2(tags);
    const u32 id3_chunk = static_cast<u32>(id3.size()) + (id3.size() % 2);
    const u32 data_size = static_cast<u32>(track.pcm.size() * sizeof(s16));
    const u32 riff_size = 4 + (8 + 16) + (8 + data_size) + (8 + id3_chunk);
    const u32 byte_rate = track.sample_rate * track.channels * 2;
    const u16 block_align = track.channels * 2;
    constexpr u16 format = 1;
    constexpr u32 fmt_size = 16;
    constexpr u16 bits = 16;
    out.write("RIFF", 4);
    out.write(reinterpret_cast<const char*>(&riff_size), 4);
    out.write("WAVE", 4);
    out.write("fmt ", 4);
    out.write(reinterpret_cast<const char*>(&fmt_size), 4);
    out.write(reinterpret_cast<const char*>(&format), 2);
    out.write(reinterpret_cast<const char*>(&track.channels), 2);
    out.write(reinterpret_cast<const char*>(&track.sample_rate), 4);
    out.write(reinterpret_cast<const char*>(&byte_rate), 4);
    out.write(reinterpret_cast<const char*>(&block_align), 2);
    out.write(reinterpret_cast<const char*>(&bits), 2);
    out.write("data", 4);
    out.write(reinterpret_cast<const char*>(&data_size), 4);
    out.write(reinterpret_cast<const char*>(track.pcm.data()),
              static_cast<std::streamsize>(data_size));
    if (!id3.empty()) {
        const u32 id3_size = static_cast<u32>(id3.size());
        out.write("id3 ", 4);
        out.write(reinterpret_cast<const char*>(&id3_size), 4);
        out.write(id3.data(), static_cast<std::streamsize>(id3.size()));
        if (id3_chunk > id3_size) {
            out.write("\0", 1);
        }
    }
    out.close();
    return out.good();
}


constexpr u32 OpusRate = 48000;
constexpr std::size_t OpusFrameSamples = 960;

void PutLE16(std::string& out, u16 value) {
    out.push_back(static_cast<char>(value & 0xFF));
    out.push_back(static_cast<char>(value >> 8));
}

void PutLE32(std::string& out, u32 value) {
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<char>((value >> shift) & 0xFF));
    }
}

u32 OggCrcUpdate(u32 crc, const u8* data, std::size_t size) {
    static const auto table = [] {
        std::array<u32, 256> out{};
        for (u32 i = 0; i < 256; ++i) {
            u32 value{i << 24};
            for (int bit = 0; bit < 8; ++bit) {
                value = (value & 0x80000000) != 0 ? (value << 1) ^ 0x04c11db7 : value << 1;
            }
            out[i] = value;
        }
        return out;
    }();
    for (std::size_t i = 0; i < size; ++i) {
        crc = (crc << 8) ^ table[(crc >> 24) ^ data[i]];
    }
    return crc;
}

class OggWriter {
public:
    OggWriter(std::ofstream& file, u32 stream_serial, u16 pre_skip)
        : out(file), serial(stream_serial), preskip(pre_skip) {}

    bool WriteHeader(std::string_view packet) {
        header_pages = true;
        return Place(reinterpret_cast<const u8*>(packet.data()), packet.size()) && FlushPage();
    }

    bool AddAudio(std::string_view packet, std::size_t samples) {
        header_pages = false;
        pending_samples += static_cast<s64>(samples);
        if (!Place(reinterpret_cast<const u8*>(packet.data()), packet.size())) {
            return false;
        }
        samples_done += pending_samples;
        pending_samples = 0;
        return body.size() < 32 * 1024 || FlushPage();
    }

    bool Finish() {
        return FlushPage(true);
    }

private:
    bool Place(const u8* data, std::size_t size) {
        std::vector<u8> values;
        std::size_t left = size;
        while (left >= 255) {
            values.push_back(255);
            left -= 255;
        }
        values.push_back(static_cast<u8>(left));
        open_packet = true;
        std::size_t at = 0;
        for (const u8 value : values) {
            if (lacing.size() == 255 && !FlushPage()) {
                return false;
            }
            lacing.push_back(value);
            body.append(reinterpret_cast<const char*>(data + at), value);
            at += value;
        }
        open_packet = false;
        return out.good();
    }

    bool FlushPage(bool eos = false) {
        u8 flags = 0;
        if (first_page) {
            flags |= 0x02;
        }
        if (page_starts_continued) {
            flags |= 0x01;
        }
        if (eos) {
            flags |= 0x04;
        }
        const s64 granule = header_pages ? 0 : preskip + samples_done;
        std::array<u8, 27> header{};
        std::memcpy(header.data(), "OggS", 4);
        header[5] = flags;
        std::memcpy(header.data() + 6, &granule, sizeof(granule));
        std::memcpy(header.data() + 14, &serial, sizeof(serial));
        std::memcpy(header.data() + 18, &page_sequence, sizeof(page_sequence));
        header[26] = static_cast<u8>(lacing.size());
        u32 crc = OggCrcUpdate(0, header.data(), header.size());
        crc = OggCrcUpdate(crc, lacing.data(), lacing.size());
        crc = OggCrcUpdate(crc, reinterpret_cast<const u8*>(body.data()), body.size());
        std::memcpy(header.data() + 22, &crc, sizeof(crc));
        out.write(reinterpret_cast<const char*>(header.data()),
                  static_cast<std::streamsize>(header.size()));
        out.write(reinterpret_cast<const char*>(lacing.data()),
                  static_cast<std::streamsize>(lacing.size()));
        out.write(body.data(), static_cast<std::streamsize>(body.size()));
        ++page_sequence;
        lacing.clear();
        body.clear();
        first_page = false;
        page_starts_continued = open_packet;
        return out.good();
    }

    std::ofstream& out;
    u32 serial;
    u16 preskip;
    bool header_pages{true};
    bool open_packet{false};
    bool page_starts_continued{false};
    s64 samples_done{};
    s64 pending_samples{};
    u32 page_sequence{};
    bool first_page{true};
    std::vector<u8> lacing;
    std::string body;
};

std::vector<s16> ResampleTo48k(const std::vector<s16>& pcm, u16 channels, u32 from_rate) {
    if (from_rate == OpusRate || channels == 0 || pcm.empty()) {
        return pcm;
    }
    const std::size_t frames = pcm.size() / channels;
    if (frames == 0) {
        return pcm;
    }
    const double ratio = static_cast<double>(OpusRate) / from_rate;
    const std::size_t out_frames =
        static_cast<std::size_t>(std::llround(static_cast<double>(frames) * ratio));
    std::vector<s16> out(out_frames * channels);
    if (ratio > 1.0) {
        const double step = 1.0 / ratio;
        for (std::size_t frame = 0; frame < out_frames; ++frame) {
            const double pos = frame * step;
            const std::size_t left =
                std::min<std::size_t>(static_cast<std::size_t>(pos), frames - 1);
            const std::size_t right = std::min(left + 1, frames - 1);
            const double frac = std::min(pos - left, 1.0);
            for (u16 ch = 0; ch < channels; ++ch) {
                const double a = pcm[left * channels + ch];
                const double b = pcm[right * channels + ch];
                out[frame * channels + ch] =
                    static_cast<s16>(std::lround(a + (b - a) * frac));
            }
        }
    } else {
        const double step = 1.0 / ratio;
        for (std::size_t frame = 0; frame < out_frames; ++frame) {
            const std::size_t begin =
                std::min<std::size_t>(static_cast<std::size_t>(frame * step), frames - 1);
            const std::size_t end =
                std::min<std::size_t>(static_cast<std::size_t>((frame + 1) * step) + 1, frames);
            for (u16 ch = 0; ch < channels; ++ch) {
                s64 sum = 0;
                for (std::size_t i = begin; i < end; ++i) {
                    sum += pcm[i * channels + ch];
                }
                out[frame * channels + ch] =
                    static_cast<s16>(std::lround(static_cast<double>(sum) / (end - begin)));
            }
        }
    }
    return out;
}

std::string Base64(const std::string& data) {
    static constexpr std::string_view alphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    u32 buffer = 0;
    int bits = 0;
    for (const char c : data) {
        buffer = (buffer << 8) | static_cast<u8>(c);
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            out.push_back(alphabet[(buffer >> bits) & 0x3F]);
        }
    }
    if (bits > 0) {
        out.push_back(alphabet[(buffer << (6 - bits)) & 0x3F]);
    }
    while (out.size() % 4 != 0) {
        out.push_back('=');
    }
    return out;
}

std::string MakePictureBlock(std::span<const u8> cover, std::string_view mime, u32 width,
                             u32 height) {
    std::string out;
    const auto put_be32 = [&out](u32 value) {
        for (int shift = 24; shift >= 0; shift -= 8) {
            out.push_back(static_cast<char>((value >> shift) & 0xFF));
        }
    };
    put_be32(3);
    put_be32(static_cast<u32>(mime.size()));
    out.append(mime);
    put_be32(0);
    put_be32(width);
    put_be32(height);
    put_be32(24);
    put_be32(0);
    put_be32(static_cast<u32>(cover.size()));
    out.append(reinterpret_cast<const char*>(cover.data()), cover.size());
    return out;
}

std::string MakeOpusTags(const TrackTags& tags) {
    std::string out = "OpusTags";
    const std::string_view vendor = "Eglantine music extraction";
    PutLE32(out, static_cast<u32>(vendor.size()));
    out.append(vendor);
    std::vector<std::string> comments;
    const auto add = [&comments](std::string_view name, const std::string& value) {
        if (!value.empty()) {
            comments.push_back(fmt::format("{}={}", name, value));
        }
    };
    add("TITLE", tags.title);
    add("ARTIST", tags.artist);
    add("ALBUM", tags.album);
    if (!tags.cover.empty()) {
        std::string_view mime;
        u32 width{};
        u32 height{};
        ImageInfo(tags.cover, mime, width, height);
        if (!mime.empty()) {
            comments.push_back("METADATA_BLOCK_PICTURE=" +
                              Base64(MakePictureBlock(tags.cover, mime, width, height)));
        }
    }
    PutLE32(out, static_cast<u32>(comments.size()));
    for (const std::string& comment : comments) {
        PutLE32(out, static_cast<u32>(comment.size()));
        out.append(comment);
    }
    return out;
}

bool WriteOpus(const std::filesystem::path& path, const DecodedTrack& track,
               const TrackTags& tags) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return false;
    }
    const std::vector<s16> pcm = ResampleTo48k(track.pcm, track.channels, track.sample_rate);
    const std::size_t frames = track.channels == 0 ? 0 : pcm.size() / track.channels;
    if (frames == 0) {
        return false;
    }

    int opus_error = OPUS_OK;
    using EncoderPtr = std::unique_ptr<OpusEncoder, void (*)(OpusEncoder*)>;
    using MsEncoderPtr = std::unique_ptr<OpusMSEncoder, void (*)(OpusMSEncoder*)>;
    EncoderPtr encoder{nullptr, &opus_encoder_destroy};
    MsEncoderPtr ms_encoder{nullptr, &opus_multistream_encoder_destroy};
    std::vector<unsigned char> mapping;
    if (track.channels <= 2) {
        encoder.reset(opus_encoder_create(OpusRate, track.channels, OPUS_APPLICATION_AUDIO,
                                           &opus_error));
    } else {
        mapping.resize(track.channels);
        for (u16 ch = 0; ch < track.channels; ++ch) {
            mapping[ch] = static_cast<unsigned char>(ch);
        }
        ms_encoder.reset(opus_multistream_encoder_create(OpusRate, track.channels,
                                                         track.channels, 0, mapping.data(),
                                                         OPUS_APPLICATION_AUDIO, &opus_error));
    }
    if (opus_error != OPUS_OK || (!encoder && !ms_encoder)) {
        return false;
    }
    const opus_int32 bitrate = track.channels == 1   ? 64000
                               : track.channels == 2 ? 96000
                                                    : 48000 * track.channels;
    opus_int32 lookahead = 0;
    if (encoder) {
        opus_encoder_ctl(encoder.get(), OPUS_SET_BITRATE(bitrate));
        opus_encoder_ctl(encoder.get(), OPUS_GET_LOOKAHEAD(&lookahead));
    } else {
        opus_multistream_encoder_ctl(ms_encoder.get(), OPUS_SET_BITRATE(bitrate));
        opus_multistream_encoder_ctl(ms_encoder.get(), OPUS_GET_LOOKAHEAD(&lookahead));
    }
    const u16 preskip = static_cast<u16>(std::clamp<opus_int32>(lookahead, 0, 0xFFFF));

    std::string head = "OpusHead";
    head.push_back('\x01');
    head.push_back(static_cast<char>(track.channels));
    PutLE16(head, preskip);
    PutLE32(head, track.sample_rate);
    PutLE16(head, 0);
    if (mapping.empty()) {
        head.push_back('\x00');
    } else {
        head.push_back('\x01');
        head.push_back(static_cast<char>(mapping.size()));
        head.push_back('\x00');
        head.append(reinterpret_cast<const char*>(mapping.data()), mapping.size());
    }

    const u32 serial =
        static_cast<u32>(Common::CityHash64(tags.title.data(), tags.title.size()) ^ pcm.size()) |
        1;
    OggWriter writer(out, serial, preskip);
    if (!writer.WriteHeader(head) || !writer.WriteHeader(MakeOpusTags(tags))) {
        return false;
    }

    std::vector<u8> packet(1275 * track.channels + 16);
    std::vector<s16> frame(OpusFrameSamples * track.channels);
    for (std::size_t start = 0; start < frames; start += OpusFrameSamples) {
        const std::size_t count = std::min(OpusFrameSamples, frames - start);
        std::fill(frame.begin(), frame.end(), s16{});
        std::memcpy(frame.data(), pcm.data() + start * track.channels,
                    count * track.channels * sizeof(s16));
        const opus_int32 size =
            encoder != nullptr
                ? opus_encode(encoder.get(), frame.data(),
                              static_cast<opus_int32>(OpusFrameSamples), packet.data(),
                              static_cast<opus_int32>(packet.size()))
                : opus_multistream_encode(ms_encoder.get(), frame.data(),
                                          static_cast<opus_int32>(OpusFrameSamples),
                                          packet.data(), static_cast<opus_int32>(packet.size()));
        if (size <= 0) {
            return false;
        }
        if (!writer.AddAudio(std::string_view{reinterpret_cast<const char*>(packet.data()),
                                               static_cast<std::size_t>(size)},
                             count)) {
            return false;
        }
    }
    const bool ok = writer.Finish();
    out.close();
    return ok && out.good();
}

bool WriteEncoded(const std::filesystem::path& path, const DecodedTrack& track,
                  Encoding encoding, const TrackTags& tags) {
    if (encoding == Encoding::Opus) {
        return WriteOpus(path, track, tags);
    }
    return WriteWav(path, track, tags);
}

std::string_view ExtensionOf(Encoding encoding) {
    return encoding == Encoding::Opus ? ".opus" : ".wav";
}

std::string CsvEscape(std::string_view value) {
    if (value.find(',') == std::string_view::npos &&
        value.find('"') == std::string_view::npos && value.find('\n') == std::string_view::npos) {
        return std::string{value};
    }
    std::string out;
    out.push_back('"');
    for (const char c : value) {
        if (c == '"') {
            out.push_back('"');
        }
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}

std::string Seconds(u64 samples, u32 sample_rate) {
    if (sample_rate == 0) {
        return "";
    }
    return fmt::format("{:.3f}", double(samples) / sample_rate);
}

u64 TrackDigest(const std::vector<s16>& pcm) {
    return Common::CityHash64(reinterpret_cast<const char*>(pcm.data()),
                              pcm.size() * sizeof(s16));
}

std::tuple<u64, u32, u16> TrackKey(const DecodedTrack& track) {
    return {TrackDigest(track.pcm), track.sample_rate, track.channels};
}

}

std::string_view KindName(Kind kind) {
    switch (kind) {
    case Kind::Bgm:
        return "bgm";
    case Kind::Cutscene:
        return "cutscene";
    case Kind::Title:
        return "title";
    case Kind::Segments:
        return "segments";
    case Kind::Stems:
        return "stems";
    default:
        return "";
    }
}

bool ScanMusic(const std::string& game_path, SourceInfo& info) {
    RealVfsFilesystem vfs;
    Collected collected;
    std::string error;
    if (!Collect(game_path, vfs, collected, error)) {
        LOG_WARNING(Loader, "Music scan of {} failed: {}", game_path, error);
        return false;
    }
    info.game_title = collected.game_title;
    info.stream_count = collected.entries.size();
    info.cover = collected.icon;
    info.kind_counts.fill(0);
    info.stream_bytes = 0;
    for (const auto& entry : collected.entries) {
        info.kind_counts[static_cast<std::size_t>(KindOf(entry.name))]++;
        info.stream_bytes += entry.file != nullptr ? entry.file->GetSize() : 0;
    }
    return true;
}

Result ExtractMusic(const std::string& game_path, const Options& options,
                    const std::function<void(const Progress&)>& progress,
                    const std::atomic_bool* cancel, Summary* summary_out,
                    std::string* error_out) {
    RealVfsFilesystem vfs;
    Collected collected;
    std::string error;
    if (!Collect(game_path, vfs, collected, error)) {
        if (error_out != nullptr) {
            *error_out = error;
        }
        return Result::InvalidSource;
    }
    if (collected.entries.empty()) {
        if (error_out != nullptr) {
            *error_out = "no music streams found (looked for BGM_/Dm_/ExampleMelody_ .bwav "
                         "under Sound/Resource/Stream)";
        }
        return Result::NoMusic;
    }
    if (std::none_of(options.kinds.begin(), options.kinds.end(), [](bool on) { return on; })) {
        if (error_out != nullptr) {
            *error_out = "no track kinds selected";
        }
        return Result::NoMusic;
    }
    for (std::size_t index = collected.entries.size(); index-- > 0;) {
        if (!options.kinds[static_cast<std::size_t>(KindOf(collected.entries[index].name))]) {
            collected.entries.erase(collected.entries.begin() +
                                    static_cast<std::ptrdiff_t>(index));
        }
    }
    if (collected.entries.empty()) {
        if (error_out != nullptr) {
            *error_out = "no streams of the selected kinds (music, cutscene, title, "
                         "segments, stems)";
        }
        return Result::NoMusic;
    }

    if (cancel != nullptr && cancel->load()) {
        return Result::Cancelled;
    }

    std::error_code ec;
    std::filesystem::create_directories(options.out_dir, ec);
    if (ec) {
        if (error_out != nullptr) {
            *error_out = fmt::format("cannot create {}: {}",
                                     Common::FS::PathToUTF8String(options.out_dir), ec.message());
        }
        return Result::IoError;
    }

    Progress state;
    state.files_total = collected.entries.size();
    for (const auto& entry : collected.entries) {
        state.bytes_total += entry.file != nullptr ? entry.file->GetSize() : 0;
    }

    struct OutputPlan {
        std::string folder;
        std::string title;
        std::string file_name;
    };
    struct CleanPlan {
        std::string folder;
        std::string title;
        std::string cue;
    };
    const std::string_view extension = ExtensionOf(options.encoding);
    std::map<std::pair<std::string, std::string>, u32> name_groups;
    std::vector<CleanPlan> cleans;
    cleans.reserve(collected.entries.size());
    for (const auto& entry : collected.entries) {
        const CleanName clean = CleanNameFor(entry.name);
        CleanPlan out;
        if (options.layout == Layout::ByKind) {
            out.folder = std::string{KindFolders[static_cast<std::size_t>(KindOf(entry.name))]};
            if (!clean.folder.empty()) {
                out.folder += '/';
                out.folder += clean.folder;
            }
        }
        out.title = std::move(clean.title);
        out.cue = std::move(clean.cue);
        ++name_groups[{Lower(out.folder), Lower(out.title)}];
        cleans.push_back(std::move(out));
    }
    std::map<std::pair<std::string, std::string>, u32> name_seen;
    std::set<std::pair<std::string, std::string>> used_names;
    std::vector<OutputPlan> plans;
    plans.reserve(cleans.size());
    for (const auto& [folder, title, cue] : cleans) {
        OutputPlan plan;
        plan.folder = folder;
        const auto key = std::make_pair(Lower(folder), Lower(title));
        std::string display = title;
        if (name_groups[key] > 1) {
            display = cue.empty() ? fmt::format("{} {}", title, ++name_seen[key])
                                  : fmt::format("{} {}", title, cue);
        }
        const std::string base = display;
        u32 extra = 1;
        while (!used_names.emplace(std::make_pair(Lower(folder), Lower(display))).second) {
            display = fmt::format("{} {}", base, ++extra);
        }
        plan.title = display;
        if (SafeOutputPath(plan.folder, display)) {
            plan.file_name = fmt::format("{}{}", display, extension);
        } else {
            plan.file_name.clear();
        }
        plans.push_back(std::move(plan));
    }

    TrackTags base_tags;
    base_tags.artist = collected.game_title.empty()
                           ? "Original OST"
                           : fmt::format("{} - Original OST", collected.game_title);
    base_tags.album = base_tags.artist;
    base_tags.cover = options.cover_override.empty() ? collected.icon : options.cover_override;
    u32 cover_width{};
    u32 cover_height{};
    ImageInfo(base_tags.cover, base_tags.cover_mime, cover_width, cover_height);

    Summary summary;
    std::string manifest_error;
    std::error_code manifest_link_ec;
    const auto manifest_path = options.out_dir / "manifest.csv";
    if (std::filesystem::is_symlink(
            std::filesystem::symlink_status(manifest_path, manifest_link_ec)) &&
        !manifest_link_ec) {
        manifest_error = "manifest.csv exists as a symlink; refusing to overwrite it";
    }
    std::ofstream manifest;
    if (manifest_error.empty()) {
        manifest.open(manifest_path, std::ios::binary | std::ios::trunc);
    }
    const bool have_manifest = manifest_error.empty() && manifest.good();
    if (!have_manifest && manifest_error.empty()) {
        manifest_error =
            fmt::format("cannot create {}", Common::FS::PathToUTF8String(manifest_path));
    }
    if (have_manifest) {
        manifest << "file,output,kind,channels,sample_rate,duration_seconds,loop_start_seconds,"
                    "loop_end_seconds,digest,duplicate_of,note\n";
    }
    std::map<std::tuple<u64, u32, u16>, std::string> seen_digests;
    std::set<std::filesystem::path> verified_folders;
    std::string progress_error;

    for (std::size_t index = 0; index < collected.entries.size(); ++index) {
        const Entry& entry = collected.entries[index];
        const OutputPlan& plan = plans[index];
        if (cancel != nullptr && cancel->load()) {
            break;
        }
        state.current = entry.name;
        if (!NotifyExtractionProgress(progress, state, progress_error)) {
            if (error_out) {
                *error_out = std::move(progress_error);
            }
            return Result::IoError;
        }

        DecodedTrack track;
        std::string note;
        u64 digest{};
        bool decoded = false;
        if (plan.file_name.empty()) {
            note = "unsafe output name (the stream name is not a valid file name)";
        } else if (entry.file == nullptr) {
            note = "file could not be opened";
        } else {
            const auto data = entry.file->ReadAllBytes();
            if (data.empty()) {
                note = "empty stream";
            } else if (DecodeBwav(data, track, note)) {
                decoded = true;
                digest = TrackDigest(track.pcm);
            }
        }

        const std::string_view kind = KindName(KindOf(entry.name));
        const std::string output_rel =
            plan.folder.empty()
                ? plan.file_name
                : plan.folder + "/" + (plan.file_name.empty() ? plan.title : plan.file_name);

        std::string duplicate_of;
        if (decoded) {
            ec.clear();
            const auto folder = TryPathFromUtf8(plan.folder);
            const auto filename = TryPathFromUtf8(plan.file_name);
            if (!folder || !filename) {
                decoded = false;
                note = "the output name could not be converted to a path";
            } else if (!folder->empty() &&
                       FolderHasSymlink(options.out_dir, *folder, verified_folders)) {
                decoded = false;
                note = "the output folder passes through a symlink or cannot be checked";
            } else {
                const auto sub = folder->empty() ? options.out_dir : options.out_dir / *folder;
                const auto output = sub / *filename;
                std::error_code link_ec;
                if (!plan.folder.empty()) {
                    std::filesystem::create_directories(sub, ec);
                }
                if (ec) {
                    decoded = false;
                    note = fmt::format("cannot create {}: {}",
                                       Common::FS::PathToUTF8String(sub), ec.message());
                } else if (std::filesystem::is_symlink(
                               std::filesystem::symlink_status(output, link_ec)) &&
                           !link_ec) {
                    decoded = false;
                    note = "an existing symlink sits at the output path";
                } else {
                    TrackTags tags = base_tags;
                    tags.title = plan.title;
                    if (!WriteEncoded(output, track, options.encoding, tags)) {
                        decoded = false;
                        note = "write failed (is the disk full?)";
                    }
                }
            }
            if (decoded) {
                const auto seen = seen_digests.find(TrackKey(track));
                if (seen != seen_digests.end()) {
                    ++summary.duplicates;
                    duplicate_of = seen->second;
                } else {
                    seen_digests.emplace(TrackKey(track), output_rel);
                }
            }
        }

        if (decoded) {
            ++summary.files_ok;
        } else {
            ++summary.files_failed;
        }
        if (have_manifest) {
            manifest << CsvEscape(entry.name) << ',' << CsvEscape(output_rel) << ','
                     << CsvEscape(kind) << ','
                     << (decoded ? std::to_string(track.channels) : "") << ','
                     << (decoded ? std::to_string(track.sample_rate) : "") << ','
                     << (decoded ? Seconds(track.pcm.size() / track.channels, track.sample_rate)
                                 : "")
                     << ','
                     << (decoded && track.loop_end >= 0
                             ? Seconds(static_cast<u64>(track.loop_start), track.sample_rate)
                             : "")
                     << ','
                     << (decoded && track.loop_end >= 0
                             ? Seconds(static_cast<u64>(track.loop_end), track.sample_rate)
                             : "")
                     << ',' << fmt::format("{:016x}", digest) << ','
                     << CsvEscape(duplicate_of) << ',' << CsvEscape(note) << '\n';
            if (!manifest.good() && manifest_error.empty()) {
                manifest_error = "failed writing manifest.csv";
            }
        }

        state.files_done++;
        state.bytes_done += entry.file != nullptr ? entry.file->GetSize() : 0;
        if (!NotifyExtractionProgress(progress, state, progress_error)) {
            if (error_out) {
                *error_out = std::move(progress_error);
            }
            return Result::IoError;
        }
    }

    if (have_manifest) {
        manifest.close();
        if (!manifest.good() && manifest_error.empty()) {
            manifest_error = "failed writing manifest.csv";
        }
    }
    if (summary_out != nullptr) {
        *summary_out = summary;
    }
    if (cancel != nullptr && cancel->load()) {
        return Result::Cancelled;
    }
    if (summary.files_ok == 0) {
        if (error_out != nullptr) {
            *error_out = manifest_error.empty()
                             ? "every stream failed to decode (see manifest.csv)"
                             : manifest_error;
        }
        return Result::IoError;
    }
    if (!manifest_error.empty()) {
        if (error_out != nullptr) {
            *error_out = manifest_error;
        }
        return Result::IoError;
    }
    return Result::Success;
}

}
