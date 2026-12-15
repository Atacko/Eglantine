// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <memory>
#include <deque>
#include "video_core/renderer_vulkan/nvn/nvn_pipeline_discovery.h"

namespace Vulkan::Nvn::Discovery {

/// A process-exclusive, background-thread writer for the observed v1 archive.
class RotatingWriter {
public:
    enum class Result { Written, Duplicate, Full, TooLarge, IoError };
    explicit RotatingWriter(size_t max_records = MAX_RECORDS, size_t max_bytes = MAX_FILE_BYTES,
                            size_t pinned = 128);
    ~RotatingWriter();
    RotatingWriter(const RotatingWriter&) = delete;
    RotatingWriter& operator=(const RotatingWriter&) = delete;

    [[nodiscard]] bool Lock(const std::filesystem::path& path);
    [[nodiscard]] bool Open(u64 title, const BuildId& build, std::span<const Inputs> records,
                            bool repair_tail);
    [[nodiscard]] bool Contains(const std::vector<u8>& framed, bool& found) const;
    [[nodiscard]] Result Append(const std::vector<u8>& framed, bool allow_rotation = true);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

/// Bounded pending overflow records. Drain is called only on the background writer thread.
class RetryQueue {
public:
    [[nodiscard]] bool Push(std::vector<u8> value);
    [[nodiscard]] bool Contains(const std::vector<u8>& value) const;
    [[nodiscard]] bool Drain(RotatingWriter& writer, size_t& rejected);
    [[nodiscard]] size_t Size() const noexcept { return entries.size(); }

private:
    size_t bytes{};
    std::deque<std::vector<u8>> entries;
};


} // namespace Vulkan::Nvn::Discovery
