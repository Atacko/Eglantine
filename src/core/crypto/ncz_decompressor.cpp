// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <zstd.h>

#include "common/common_types.h"
#include "common/logging.h"
#include "common/zstd_compression.h"
#include "core/crypto/aes_util.h"
#include "core/crypto/key_manager.h"
#include "core/crypto/ncz_decompressor.h"
#include "core/file_sys/vfs/vfs.h"

namespace Core::Crypto {

namespace {

constexpr u64 HeaderSize = 0x4000;
constexpr std::size_t SectionWire = 0x40;
constexpr std::size_t BlockFixed = 0x18;
constexpr std::size_t Chunk = 0x100000;
constexpr u64 MaxSectionCount = 0x10000;
constexpr std::array<u8, 8> SectionsMagic{'N', 'C', 'Z', 'S', 'E', 'C', 'T', 'N'};
constexpr std::array<u8, 8> BlockMagic{'N', 'C', 'Z', 'B', 'L', 'O', 'C', 'K'};

struct Section {
    s64 offset, size;
    u64 crypto_type;
    Key128 key, counter;
    bool Ctr() const { return crypto_type == 3 || crypto_type == 4; }
};

struct Block {
    u64 offset;
    u32 size;
};

struct BlockHeader {
    u64 block_size;
    u64 decompressed_size;
    std::vector<Block> blocks;
};

u64 Le(const u8* p, std::size_t n) {
    u64 v = 0;
    for (std::size_t i = n; i-- > 0;) v = (v << 8) | p[i];
    return v;
}

void SetIv(Key128& iv, const Key128& base, u64 off) {
    iv = base;
    u64 blk = off >> 4;
    for (std::size_t i = 0; i < 8; ++i) { iv[15 - i] = static_cast<u8>(blk & 0xFF); blk >>= 8; }
}

std::optional<std::pair<std::vector<Section>, std::optional<BlockHeader>>> ParseHeader(
    const FileSys::VirtualFile& f, u64& payload_start) {
    const u64 fsize = f->GetSize();
    if (fsize < HeaderSize + 16) return std::nullopt;

    const auto head = f->ReadBytes(16, HeaderSize);
    if (head.size() != 16 || !std::equal(head.begin(), head.begin() + 8, SectionsMagic.begin()))
        return std::nullopt;
    const u64 count = Le(head.data() + 8, 8);
    if (count == 0 || count > MaxSectionCount || count * SectionWire > fsize - HeaderSize - 16)
        return std::nullopt;

    const auto table = f->ReadBytes(count * SectionWire, HeaderSize + 16);
    if (table.size() != count * SectionWire) return std::nullopt;

    std::vector<Section> sections;
    sections.reserve(count + 1);
    for (u64 i = 0; i < count; ++i) {
        const u8* e = table.data() + i * SectionWire;
        Section s{};
        s.offset = static_cast<s64>(Le(e, 8));
        s.size = static_cast<s64>(Le(e + 8, 8));
        if (s.offset < 0 || s.size < 0 ||
            s.size > (std::numeric_limits<s64>::max)() - s.offset ||
            static_cast<u64>(s.offset + s.size) > (std::numeric_limits<std::size_t>::max)()) {
            LOG_ERROR(Crypto, "Invalid NCZ extent in section {}", i);
            return std::nullopt;
        }
        s.crypto_type = Le(e + 16, 8);
        std::memcpy(s.key.data(), e + 32, 16);
        std::memcpy(s.counter.data(), e + 48, 16);
        sections.push_back(s);
    }

    const u64 block_start = HeaderSize + 16 + count * SectionWire;
    const auto fixed = f->ReadBytes(BlockFixed, block_start);
    std::optional<BlockHeader> bh;
    if (fixed.size() == BlockFixed &&
        std::equal(fixed.begin(), fixed.begin() + 8, BlockMagic.begin())) {
        BlockHeader b{};
        const u32 exponent = fixed[11];
        const s32 n = static_cast<s32>(Le(fixed.data() + 12, 4));
        if (exponent < 14 || exponent > 32 || n <= 0) {
            LOG_ERROR(Crypto, "Invalid NCZBLOCK header (block exponent {}, count {})", exponent, n);
            return std::nullopt;
        }
        b.block_size = 1ULL << exponent;
        b.decompressed_size = Le(fixed.data() + 16, 8);
        const u64 table_start = block_start + BlockFixed;
        const u64 table_size = static_cast<u64>(n) * 4;
        if (table_start > fsize || table_size > fsize - table_start ||
            static_cast<u64>(n) > b.blocks.max_size()) {
            LOG_ERROR(Crypto, "Truncated NCZBLOCK size table ({} blocks)", n);
            return std::nullopt;
        }
        const auto sizes = f->ReadBytes(table_size, table_start);
        if (sizes.size() != table_size) return std::nullopt;
        payload_start = table_start + table_size;
        u64 offset = payload_start;
        b.blocks.reserve(n);
        for (s32 i = 0; i < n; ++i) {
            const u32 size = static_cast<u32>(Le(sizes.data() + static_cast<u64>(i) * 4, 4));
            if (size > fsize - offset) {
                LOG_ERROR(Crypto, "NCZBLOCK payload ends inside block {}", i);
                return std::nullopt;
            }
            b.blocks.push_back({offset, size});
            offset += size;
        }
        bh = std::move(b);
    } else {
        payload_start = block_start;
    }

    if (!sections.empty() && sections[0].offset > static_cast<s64>(HeaderSize)) {
        Section fake{};
        fake.offset = static_cast<s64>(HeaderSize);
        fake.size = sections[0].offset - static_cast<s64>(HeaderSize);
        sections.insert(sections.begin(), fake);
    }
    return std::make_pair(std::move(sections), std::move(bh));
}

class BlockReader {
public:
    BlockReader(FileSys::VirtualFile f, BlockHeader bh)
        : source{std::move(f)}, block_size{bh.block_size}, blocks{std::move(bh.blocks)},
          decompressed_size{bh.decompressed_size} {}

    std::size_t ReadAt(u64 position, std::span<u8> out) {
        std::size_t done = 0;
        while (done < out.size() && position < decompressed_size) {
            const u64 id = position / block_size;
            if (id >= blocks.size()) break;
            if (cache_id != id && !Load(id)) break;
            const u64 in = position - id * block_size;
            if (in >= cache_size) break;
            const std::size_t n = static_cast<std::size_t>(std::min(
                {static_cast<u64>(out.size() - done), cache_size - in,
                 decompressed_size - position}));
            std::memcpy(out.data() + done, cache.get() + in, n);
            done += n;
            position += n;
        }
        return done;
    }

private:
    bool Load(u64 id) {
        u64 want = block_size;
        if (id + 1 == blocks.size()) {
            const u64 rem = decompressed_size % block_size;
            if (rem > 0) want = rem;
        }
        if (want > cache_capacity) {
            if (want > static_cast<u64>((std::numeric_limits<std::ptrdiff_t>::max)())) {
                LOG_ERROR(Crypto, "NCZBLOCK {} needs an unrepresentable {}-byte buffer", id, want);
                return false;
            }
            std::unique_ptr<u8[]> buffer{new (std::nothrow) u8[static_cast<std::size_t>(want)]};
            if (!buffer) {
                LOG_ERROR(Crypto, "Could not allocate {} bytes for NCZBLOCK {}", want, id);
                return false;
            }
            cache = std::move(buffer);
            cache_capacity = want;
        }
        cache_id = ~0ULL;
        const auto [offset, csize] = blocks[id];
        const std::span<u8> output{cache.get(), static_cast<std::size_t>(want)};
        if (csize < want) {
            const auto comp = source->ReadBytes(csize, offset);
            if (comp.size() != csize ||
                Common::Compression::DecompressDataZSTD(comp, output) != want) {
                LOG_ERROR(Crypto, "Could not decode NCZBLOCK {} at offset {:#x}", id, offset);
                return false;
            }
        } else if (source->Read(output.data(), output.size(), offset) != output.size()) {
            LOG_ERROR(Crypto, "Could not read raw NCZBLOCK {} at offset {:#x}", id, offset);
            return false;
        }
        cache_size = want;
        cache_id = id;
        return true;
    }

    FileSys::VirtualFile source;
    u64 block_size;
    std::vector<Block> blocks;
    u64 decompressed_size;
    u64 cache_id = ~0ULL;
    std::unique_ptr<u8[]> cache;
    u64 cache_capacity{};
    u64 cache_size{};
};

class BlockNczFile final : public FileSys::VfsFile {
public:
    BlockNczFile(std::string name_, std::vector<u8> hdr_, std::vector<Section> sections_,
                 std::unique_ptr<BlockReader> body_)
        : name{std::move(name_)}, hdr{std::move(hdr_)}, sections{std::move(sections_)},
          body{std::move(body_)} {
        nca_size = HeaderSize;
        for (const auto& s : sections)
            nca_size = std::max<u64>(nca_size, static_cast<u64>(s.offset + s.size));
        ciphers.reserve(sections.size());
        for (const auto& s : sections)
            ciphers.push_back(s.Ctr() ? std::make_unique<AESCipher<Key128>>(s.key, Mode::CTR)
                                      : nullptr);
    }

    std::string GetName() const override { return name; }
    std::size_t GetSize() const override { return static_cast<std::size_t>(nca_size); }
    bool Resize(std::size_t) override { return false; }
    FileSys::VirtualDir GetContainingDirectory() const override { return nullptr; }
    bool IsWritable() const override { return false; }
    bool IsReadable() const override { return true; }

    std::size_t Read(u8* data, std::size_t len, std::size_t off) const override {
        if (off >= nca_size) return 0;
        len = static_cast<std::size_t>(std::min<u64>(len, nca_size - off));
        const u64 end = off + len;
        u64 pos = off;
        if (pos < HeaderSize) {
            const u64 n = std::min<u64>(end, HeaderSize) - pos;
            std::memcpy(data, hdr.data() + pos, static_cast<std::size_t>(n));
            pos += n;
        }
        std::scoped_lock lock{mutex};
        for (std::size_t i = 0; i < sections.size() && pos < end; ++i) {
            const auto& s = sections[i];
            const u64 begin = std::max<u64>(static_cast<u64>(s.offset), HeaderSize);
            const u64 stop = std::max<u64>(static_cast<u64>(s.offset + s.size), begin);
            if (stop <= pos) continue;
            if (pos < begin) {
                const u64 g = std::min(end, begin);
                std::memset(data + (pos - off), 0, static_cast<std::size_t>(g - pos));
                pos = g;
                if (pos >= end) break;
            }
            const u64 pe = std::min(end, stop);
            const std::span<u8> piece(data + (pos - off), static_cast<std::size_t>(pe - pos));
            if (body->ReadAt(pos - HeaderSize, piece) != piece.size())
                return static_cast<std::size_t>(pos - off);
            if (ciphers[i]) {
                Key128 iv{};
                SetIv(iv, s.counter, pos);
                ciphers[i]->SetIV(iv);
                ciphers[i]->Transcode(piece.data(), piece.size(), piece.data(), Op::Encrypt);
            }
            pos = pe;
        }
        return len;
    }

    std::size_t Write(const u8*, std::size_t, std::size_t) override { return 0; }
    bool Rename(std::string_view) override { return false; }

private:
    const std::string name;
    const std::vector<u8> hdr;
    const std::vector<Section> sections;
    const std::unique_ptr<BlockReader> body;
    std::vector<std::unique_ptr<AESCipher<Key128>>> ciphers;
    mutable std::mutex mutex;
    u64 nca_size{};
};

class SolidNczFile final : public FileSys::VfsFile {
public:
    SolidNczFile(std::string name_, FileSys::VirtualFile source_,
                 std::vector<Section> sections_, u64 payload_start_, std::vector<u8> header)
        : name{std::move(name_)}, source{std::move(source_)}, sections{std::move(sections_)},
          payload_start{payload_start_}, data{std::move(header)}, frontier{HeaderSize} {}

    ~SolidNczFile() override {
        if (stream != nullptr) ZSTD_freeDStream(stream);
    }

    std::string GetName() const override { return name; }
    std::size_t GetSize() const override {
        u64 size = HeaderSize;
        for (const auto& s : sections)
            size = std::max<u64>(size, static_cast<u64>(s.offset + s.size));
        return static_cast<std::size_t>(size);
    }
    bool Resize(std::size_t) override { return false; }
    FileSys::VirtualDir GetContainingDirectory() const override { return nullptr; }
    bool IsWritable() const override { return false; }
    bool IsReadable() const override { return true; }

    std::size_t Read(u8* out, std::size_t len, std::size_t off) const override {
        std::scoped_lock lock{mutex};
        const u64 nca_size = GetSize();
        if (off >= nca_size) return 0;
        len = static_cast<std::size_t>(std::min<u64>(len, nca_size - off));
        const u64 needed = off + len;
        if (needed > frontier && !DecodeTo(needed)) return 0;
        std::memcpy(out, data.data() + off, len);
        return len;
    }

    std::size_t Write(const u8*, std::size_t, std::size_t) override { return 0; }
    bool Rename(std::string_view) override { return false; }

private:
    bool DecodeTo(u64 needed) const {
        if (stream == nullptr) {
            stream = ZSTD_createDStream();
            if (stream == nullptr) return false;
            ZSTD_DCtx_setParameter(stream, ZSTD_d_windowLogMax, 31);
            read_pos = payload_start;
        }

        const u64 file_size = source->GetSize();
        std::vector<u8> out_buf(Chunk);

        std::size_t index = 0;
        for (; index < sections.size(); ++index) {
            const auto& s = sections[index];
            const u64 begin = std::max<u64>(static_cast<u64>(s.offset), HeaderSize);
            const u64 end = std::max<u64>(static_cast<u64>(s.offset) + static_cast<u64>(s.size),
                                          begin);
            if (end > frontier) break;
        }

        for (; index < sections.size() && frontier < needed; ++index) {
            const auto& s = sections[index];
            const u64 begin = std::max<u64>(static_cast<u64>(s.offset), HeaderSize);
            const u64 end = std::max<u64>(static_cast<u64>(s.offset) + static_cast<u64>(s.size),
                                          begin);
            if (end <= frontier) continue;
            u64 pos = std::max<u64>(begin, frontier);

            std::optional<AESCipher<Key128>> cipher;
            if (s.Ctr()) cipher.emplace(s.key, Mode::CTR);

            while (pos < end && frontier < needed) {
                const u64 want = std::min<u64>(end - pos, out_buf.size());
                std::size_t produced = 0;
                while (produced < want) {
                    if (in.pos >= in.size) {
                        const u64 remaining = file_size - read_pos;
                        const std::size_t chunk = static_cast<std::size_t>(
                            std::min<u64>(Chunk, remaining));
                        if (chunk == 0) { LOG_ERROR(Crypto, "Solid NCZ: truncated"); return false; }
                        const auto bytes = source->ReadBytes(chunk, read_pos);
                        if (bytes.empty()) { LOG_ERROR(Crypto, "Solid NCZ: truncated"); return false; }
                        read_pos += bytes.size();
                        in_buf.assign(bytes.begin(), bytes.end());
                        in.src = in_buf.data();
                        in.size = in_buf.size();
                        in.pos = 0;
                    }
                    ZSTD_outBuffer outb{out_buf.data() + produced, want - produced, 0};
                    const std::size_t res = ZSTD_decompressStream(stream, &outb, &in);
                    if (ZSTD_isError(res)) {
                        LOG_ERROR(Crypto, "Solid NCZ: zstd error");
                        return false;
                    }
                    produced += outb.pos;
                }
                if (cipher) {
                    Key128 iv{};
                    SetIv(iv, s.counter, pos);
                    cipher->SetIV(iv);
                    cipher->Transcode(out_buf.data(), produced, out_buf.data(), Op::Encrypt);
                }
                data.insert(data.end(), out_buf.begin(), out_buf.begin() + produced);
                pos += produced;
                frontier = pos;
            }
        }
        return frontier >= needed;
    }

    const std::string name;
    const FileSys::VirtualFile source;
    const std::vector<Section> sections;
    const u64 payload_start;
    mutable std::mutex mutex;
    mutable std::vector<u8> data;
    mutable ZSTD_DStream* stream = nullptr;
    mutable u64 read_pos = 0;
    mutable u64 frontier = 0;
    mutable std::vector<u8> in_buf;
    mutable ZSTD_inBuffer in{nullptr, 0, 0};
};

FileSys::VirtualFile OpenNcz(const FileSys::VirtualFile& f, std::string_view name,
                             bool allow_solid) {
    if (!f) return nullptr;
    u64 ps = 0;
    auto parsed = ParseHeader(f, ps);
    if (!parsed) return nullptr;
    auto& [sections, block] = *parsed;

    if (block) {
        auto hdr = f->ReadBytes(HeaderSize, 0);
        if (hdr.size() != HeaderSize) return nullptr;
        std::unique_ptr<BlockReader> body{new (std::nothrow) BlockReader(f, std::move(*block))};
        if (!body) {
            LOG_ERROR(Crypto, "Could not allocate a block reader for NCZ {}", name);
            return nullptr;
        }
        return std::make_shared<BlockNczFile>(std::string{name}, std::move(hdr),
                                              std::move(sections), std::move(body));
    }

    if (allow_solid) {
        auto header = f->ReadBytes(HeaderSize, 0);
        if (header.size() != HeaderSize) return nullptr;
        return std::make_shared<SolidNczFile>(std::string{name}, f, std::move(sections), ps,
                                              std::move(header));
    }

    LOG_DEBUG(Crypto, "Solid NCZ {} skipped (only NCZBLOCK is supported for play)", name);
    return nullptr;
}

}

bool IsBlockCompressedNCZ(const FileSys::VirtualFile& f) {
    if (!f) return false;
    u64 ps = 0;
    const auto p = ParseHeader(f, ps);
    return p && p->second.has_value();
}

FileSys::VirtualFile DecompressNCZ(const FileSys::VirtualFile& f, std::string_view name) {
    return OpenNcz(f, name, false);
}

FileSys::VirtualFile DecompressNCZForInstall(const FileSys::VirtualFile& f,
                                             std::string_view name) {
    return OpenNcz(f, name, true);
}

}
