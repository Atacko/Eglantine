// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/common_types.h"

namespace VideoCommon::NvnDrawProbe {

inline constexpr size_t StageCount = 8;
inline constexpr size_t MaxStreams = 4;
inline constexpr u32 MaxDumpCount = 8;

struct Stream {
    u32 slot{};
    u64 address{};
    u64 size{};
    u64 pool_offset{};
    u64 pool_address{};
    bool staged{};
};

struct DrawInfo {
    std::array<u64, StageCount> hashes{};
    u32 mode{};
    u32 count{};
    bool indexed{};
    bool indirect{};
    bool mesh{};
    u32 stream_count{};
    std::array<Stream, MaxStreams> streams{};
    u64 index_address{};
    u64 index_bytes{};
    u32 index_type{};
    bool index_staged{};
};

struct Row {
    DrawInfo first;
    u64 draws{};
    u64 elements{};
    u64 skipped{};
};

struct DispatchInfo {
    u64 hash{};
    std::array<u32, 3> groups{};
    bool indirect{};
};

struct DispatchRow {
    u64 hash{};
    u64 count{};
    u64 groups{};
    u64 indirect{};
    u64 skipped{};
};

struct Census {
    u64 present{};
    u64 draws{};
    u64 skipped{};
    std::vector<Row> rows;
    u64 dispatches{};
    u64 skipped_dispatches{};
    std::vector<DispatchRow> dispatch_rows;
};

enum class SkipMode { Skip, Only };

namespace Detail {
extern std::atomic<bool> g_active;
}

[[nodiscard]] inline bool Active() {
    return Detail::g_active.load(std::memory_order_relaxed);
}

[[nodiscard]] bool OnDraw(const DrawInfo& info);
[[nodiscard]] bool OnDispatch(const DispatchInfo& info);
void OnPresent();
struct DumpTicket {
    std::string path;
    u32 index{};
    u32 count{};
    u64 generation{};
};
[[nodiscard]] std::optional<DumpTicket> DumpRequested(const DrawInfo& info);
[[nodiscard]] std::optional<DumpTicket> DumpRequested(const DispatchInfo& info);
void WriteDump(const DumpTicket& ticket, std::string_view text);
void AppendRows(std::string& text, std::span<const u8> bytes);

bool ArmCensus(u32 presents);
[[nodiscard]] Census LastCensus();
void Reset();
void SetSkip(std::vector<u64> hashes, SkipMode mode);
void GetSkip(std::vector<u64>& hashes, SkipMode& mode);
void ArmDump(u64 hash, std::string directory, u32 count = 1);
struct DumpState {
    bool armed{};
    bool done{};
    u64 hash{};
    u32 count{};
    u32 written{};
    std::string kind;
    std::string path;
    std::string error;
};
[[nodiscard]] DumpState GetDump();

}
