// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2019 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <memory>
#include <zstd.h>

#include "common/zstd_compression.h"

namespace Common::Compression {

std::vector<u8> CompressDataZSTD(const u8* source, std::size_t source_size, s32 compression_level) {
    compression_level = std::clamp(compression_level, 1, ZSTD_maxCLevel());

    const std::size_t max_compressed_size = ZSTD_compressBound(source_size);
    std::vector<u8> compressed(max_compressed_size);

    const std::size_t compressed_size =
        ZSTD_compress(compressed.data(), compressed.size(), source, source_size, compression_level);

    if (ZSTD_isError(compressed_size)) {
        // Compression failed
        return {};
    }

    compressed.resize(compressed_size);

    return compressed;
}

std::vector<u8> CompressDataZSTDDefault(const u8* source, std::size_t source_size) {
    return CompressDataZSTD(source, source_size, ZSTD_CLEVEL_DEFAULT);
}

std::vector<u8> DecompressDataZSTD(std::span<const u8> compressed) {
    return TryDecompressDataZSTD(compressed, std::vector<u8>{}.max_size())
        .value_or(std::vector<u8>{});
}

std::optional<std::vector<u8>> TryDecompressDataZSTD(std::span<const u8> compressed,
                                                     std::size_t max_size) {
    // The size comes from the frame header, so check it before allocating
    const unsigned long long decompressed_size =
        ZSTD_getFrameContentSize(compressed.data(), compressed.size());
    if (decompressed_size == ZSTD_CONTENTSIZE_ERROR ||
        decompressed_size == ZSTD_CONTENTSIZE_UNKNOWN || decompressed_size > max_size) {
        return std::nullopt;
    }

    // Stream in chunks so a malformed frame declaring a large content size fails before
    // allocating the full declared buffer.
    std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)> dctx{ZSTD_createDCtx(), &ZSTD_freeDCtx};
    if (!dctx) {
        return std::nullopt;
    }

    constexpr std::size_t ChunkSize = 1ULL << 20; // 1 MiB
    const std::size_t target_size = static_cast<std::size_t>(decompressed_size);
    std::vector<u8> decompressed;
    ZSTD_inBuffer input{compressed.data(), compressed.size(), 0};
    std::size_t last_ret = 1;

    while (last_ret != 0) {
        const std::size_t remaining = target_size - decompressed.size();
        const std::size_t prev_in_pos = input.pos;
        if (remaining == 0) {
            u8 probe = 0;
            ZSTD_outBuffer output{&probe, 0, 0};
            last_ret = ZSTD_decompressStream(dctx.get(), &output, &input);
            if (ZSTD_isError(last_ret) || (last_ret != 0 && input.pos == prev_in_pos)) {
                return std::nullopt;
            }
            continue;
        }
        const std::size_t step = std::min(ChunkSize, remaining);
        const std::size_t old_size = decompressed.size();
        if (old_size + step > decompressed.capacity()) {
            const std::size_t doubled = decompressed.capacity() <= target_size / 2
                                            ? decompressed.capacity() * 2
                                            : target_size;
            decompressed.reserve(std::min(target_size, std::max(old_size + step, doubled)));
        }
        decompressed.resize(old_size + step);
        ZSTD_outBuffer output{decompressed.data() + old_size, step, 0};
        last_ret = ZSTD_decompressStream(dctx.get(), &output, &input);
        if (ZSTD_isError(last_ret)) {
            return std::nullopt;
        }
        decompressed.resize(old_size + output.pos);
        if (last_ret != 0 && output.pos == 0 && input.pos == prev_in_pos) {
            return std::nullopt;
        }
    }

    if (input.pos != input.size || decompressed.size() != target_size) {
        return std::nullopt;
    }
    return decompressed;
}

std::size_t DecompressDataZSTD(std::span<const u8> compressed, std::span<u8> output) {
    const std::size_t result =
        ZSTD_decompress(output.data(), output.size(), compressed.data(), compressed.size());
    return ZSTD_isError(result) ? 0 : result;
}

} // namespace Common::Compression
