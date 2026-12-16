// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <chrono>
#include <fstream>
#include <unordered_map>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

#include "common/cityhash.h"
#include "video_core/renderer_vulkan/nvn/nvn_discovery_writer.h"

namespace Vulkan::Nvn::Discovery {

constexpr size_t HEADER_BYTES = 8 + 3 * sizeof(u32) + sizeof(u64) + BuildId{}.size();

struct RotatingWriter::Impl {
    struct Frame {
        u128 hash;
        size_t offset;
        size_t size;
    };
    explicit Impl(size_t records, size_t bytes, size_t keep)
        : max_records{records}, max_bytes{bytes}, pinned{keep} {}
    ~Impl() {
        appender.Close();
#ifdef _WIN32
        if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
#else
        if (lock >= 0) close(lock);
#endif
    }
    enum class RewriteResult { NotSaved, SavedOpen, SavedClosed };
    RewriteResult Rewrite(std::span<const Frame> selected) {
        std::error_code ec;
        if (std::filesystem::file_size(path, ec) != file_bytes || ec) return RewriteResult::NotSaved;
        std::ifstream input(path, std::ios::binary);
        if (!input) return RewriteResult::NotSaved;
        std::vector<std::vector<u8>> frames_to_save;
        frames_to_save.reserve(selected.size());
        for (const auto& frame : selected) {
            std::vector<u8> raw(frame.size);
            input.seekg(static_cast<std::streamoff>(frame.offset));
            input.read(reinterpret_cast<char*>(raw.data()), raw.size());
            if (!input || Common::CityHash128(reinterpret_cast<const char*>(raw.data()), raw.size()) != frame.hash) return RewriteResult::NotSaved;
            frames_to_save.push_back(std::move(raw));
        }
        input.close();
        if (std::filesystem::file_size(path, ec) != file_bytes || ec) return RewriteResult::NotSaved;
        appender.Close();
        const bool saved = SaveFramed(path, title, build, frames_to_save);
        const bool opened = appender.Open(path);
        if (!saved) return RewriteResult::NotSaved;
        return opened ? RewriteResult::SavedOpen : RewriteResult::SavedClosed;
    }
    bool Reload() {
        appender.Close();
        std::vector<Inputs> records;
        const auto result = Load(path, title, build, records);
        if (result.status != Disk::LoadStatus::Loaded) return false;
        if (result.HasBadTail() && !Save(path, title, build, records)) return false;
        std::vector<Frame> loaded;
        std::unordered_multimap<Disk::ContentId, size_t, Disk::ContentIdHash> new_index;
        size_t offset = HEADER_BYTES;
        for (const auto& record : records) {
            const auto bytes = Encode(record);
            if (bytes.empty()) return false;
            const auto hash = Common::CityHash128(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            new_index.emplace(Disk::ContentId{hash[0], hash[1]}, loaded.size());
            loaded.push_back({hash, offset, bytes.size()});
            offset += bytes.size();
        }
        frames = std::move(loaded);
        index = std::move(new_index);
        file_bytes = offset;
        if (!appender.Open(path)) return false;
        needs_reload = false;
        return true;
    }
    std::filesystem::path path;
    u64 title{};
    BuildId build{};
    size_t max_records;
    size_t max_bytes;
    const size_t pinned;
    size_t file_bytes{};
    bool locked{};
    bool needs_reload{};
    Disk::Appender appender;
    std::vector<Frame> frames;
    std::unordered_multimap<Disk::ContentId, size_t, Disk::ContentIdHash> index;
#ifdef _WIN32
    HANDLE lock{INVALID_HANDLE_VALUE};
#else
    int lock{-1};
#endif
};

RotatingWriter::RotatingWriter(size_t max_records, size_t max_bytes, size_t pinned)
    : impl{std::make_unique<Impl>(max_records, max_bytes, pinned)} {}
RotatingWriter::~RotatingWriter() = default;

bool RotatingWriter::Lock(const std::filesystem::path& path) {
    if (impl->locked) return false;
    impl->path = path;
    auto lock_path = path;
    lock_path += ".writer.lock";
#ifdef _WIN32
    impl->lock = CreateFileW(lock_path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                             OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    impl->locked = impl->lock != INVALID_HANDLE_VALUE;
    return impl->locked;
#else
    impl->lock = open(lock_path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (impl->lock < 0) return false;
    if (flock(impl->lock, LOCK_EX | LOCK_NB) == 0) {
        impl->locked = true;
        return true;
    }
    close(impl->lock);
    impl->lock = -1;
    return false;
#endif
}

bool RotatingWriter::Open(u64 title, const BuildId& build, std::span<const Inputs> records,
                          bool repair_tail) {
    if (!impl->locked || !HasIdentity(title, build)) return false;
    impl->title = title;
    impl->build = build;
    impl->file_bytes = HEADER_BYTES;
    for (const auto& record : records) {
        auto bytes = Encode(record);
        if (bytes.empty()) return false;
        const auto hash = Common::CityHash128(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        impl->frames.push_back({hash, impl->file_bytes, bytes.size()});
        impl->index.emplace(Disk::ContentId{hash[0], hash[1]}, impl->frames.size() - 1);
        impl->file_bytes += bytes.size();
    }
    if (repair_tail && !Save(impl->path, title, build, records)) return false;
    return impl->appender.Open(impl->path);
}

bool RotatingWriter::Contains(const std::vector<u8>& framed, bool& found) const {
    found = false;
    const auto hash = Common::CityHash128(reinterpret_cast<const char*>(framed.data()), framed.size());
    const auto [first, last] = impl->index.equal_range(Disk::ContentId{hash[0], hash[1]});
    for (auto it = first; it != last; ++it) {
        const auto& frame = impl->frames[it->second];
        if (frame.size == framed.size()) {
            std::ifstream input(impl->path, std::ios::binary);
            std::vector<u8> existing(frame.size);
            input.seekg(static_cast<std::streamoff>(frame.offset));
            input.read(reinterpret_cast<char*>(existing.data()), existing.size());
            if (!input) return false;
            if (existing == framed) {
                found = true;
                return true;
            }
        }
    }
    return true;
}

RotatingWriter::Result RotatingWriter::Append(const std::vector<u8>& framed, bool allow_rotation) {
    if (framed.empty() || framed.size() > impl->max_bytes - (std::min)(impl->max_bytes, HEADER_BYTES) ||
        impl->max_records == 0) return Result::TooLarge;
    if (impl->needs_reload && (!allow_rotation || !impl->Reload())) return Result::IoError;
    if (!impl->appender.IsOpen() && !impl->appender.Open(impl->path)) return Result::IoError;
    bool found = false;
    if (!Contains(framed, found)) return Result::IoError;
    if (found) return Result::Duplicate;
    const auto hash = Common::CityHash128(reinterpret_cast<const char*>(framed.data()), framed.size());
    if (impl->frames.size() >= impl->max_records ||
        framed.size() > impl->max_bytes - (std::min)(impl->max_bytes, impl->file_bytes)) {
        if (!allow_rotation) return Result::Full;
        const size_t desired_count = (std::max)(size_t{1}, impl->max_records * 3 / 4);
        const size_t desired_bytes = (std::max)(framed.size() + HEADER_BYTES, impl->max_bytes * 3 / 4);
        auto selected = impl->frames;
        size_t bytes = impl->file_bytes;
        // Compact once, preserving the startup prefix and the most recent records.
        const size_t keep = (std::min)(impl->pinned, selected.size());
        size_t discard = 0;
        while (keep + discard < selected.size() &&
               (selected.size() - discard >= desired_count ||
                bytes > desired_bytes - framed.size())) {
            bytes -= selected[keep + discard].size;
            ++discard;
        }
        selected.erase(selected.begin() + keep, selected.begin() + keep + discard);
        while (!selected.empty() && (selected.size() >= impl->max_records ||
                                     bytes > impl->max_bytes - framed.size())) {
            bytes -= selected.back().size;
            selected.pop_back();
        }
        const auto rewrite = impl->Rewrite(selected);
        if (rewrite == Impl::RewriteResult::NotSaved) return Result::IoError;
        impl->frames = std::move(selected);
        impl->file_bytes = bytes;
        size_t offset = HEADER_BYTES;
        impl->index.clear();
        for (size_t i = 0; i < impl->frames.size(); ++i) {
            auto& frame = impl->frames[i];
            frame.offset = offset;
            impl->index.emplace(Disk::ContentId{frame.hash[0], frame.hash[1]}, i);
            offset += frame.size;
        }
        if (rewrite == Impl::RewriteResult::SavedClosed) {
            impl->needs_reload = true;
            return Result::IoError;
        }
    }
    std::error_code ec;
    if (std::filesystem::file_size(impl->path, ec) != impl->file_bytes || ec) return Result::IoError;
    if (!impl->appender.Append(framed)) {
        impl->needs_reload = true;
        return Result::IoError;
    }
    impl->frames.push_back({hash, impl->file_bytes, framed.size()});
    impl->index.emplace(Disk::ContentId{hash[0], hash[1]}, impl->frames.size() - 1);
    impl->file_bytes += framed.size();
    return Result::Written;
}

bool RetryQueue::Push(std::vector<u8> value) {
    constexpr size_t MAX_RETRY_BYTES = 8 * 1024 * 1024;
    if (Contains(value)) return true;
    if (value.size() > MAX_RETRY_BYTES - bytes) return false;
    bytes += value.size();
    entries.push_back(std::move(value));
    return true;
}

bool RetryQueue::Contains(const std::vector<u8>& value) const {
    return std::ranges::any_of(entries, [&](const auto& item) { return item == value; });
}

bool RetryQueue::Drain(RotatingWriter& writer, size_t& rejected) {
    rejected = 0;
    while (!entries.empty()) {
        auto result = writer.Append(entries.front());
        if (result == RotatingWriter::Result::IoError) {
            std::this_thread::sleep_for(std::chrono::milliseconds{20});
            result = writer.Append(entries.front());
        }
        if (result == RotatingWriter::Result::IoError) return false;
        rejected += result == RotatingWriter::Result::TooLarge;
        bytes -= entries.front().size();
        entries.pop_front();
    }
    return true;
}


} // namespace Vulkan::Nvn::Discovery
