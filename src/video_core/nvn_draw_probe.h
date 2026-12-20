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
inline constexpr u32 MaxDumpCount = 512;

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
    u32 ordinal{};
};
[[nodiscard]] std::optional<DumpTicket> DumpRequested(const DrawInfo& info);
[[nodiscard]] std::optional<DumpTicket> DumpRequested(const DispatchInfo& info);
void WriteDump(const DumpTicket& ticket, std::string_view text);
void AppendRows(std::string& text, std::span<const u8> bytes);

bool ArmCensus(u32 presents);
[[nodiscard]] Census LastCensus();
enum class FrameCensus { Pending, Ready, Gone };
[[nodiscard]] u64 ArmFrameCensus();
[[nodiscard]] FrameCensus TakeFrameCensus(u64 token, Census& out);
[[nodiscard]] bool FrameCensusCollecting(u64 token);
void CancelFrameCensus(u64 token);
void Reset();
void SetSkip(std::vector<u64> hashes, SkipMode mode);
void GetSkip(std::vector<u64>& hashes, SkipMode& mode);
struct SkipRange {
    u32 first{};
    u32 end{UINT32_MAX};
};
void SetSkipRange(SkipRange range);
[[nodiscard]] SkipRange GetSkipRange();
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

enum class Switch : u32 {
    VtxMirror,
    VtxCov,
    VertexStage,
    IndexStage,
    MirrorHashAlways,
    TexHashAlways,
    ConditionPrefetch,
    RelaxDepthEqual,
    UboMirror,
    UboSnapshotAll,
    MkwLazyRaw,
    StorageSnapshot,
    SubmitHashes,
    SyncReplay,
    StorageMirror,
    StateCache,
    SyncGpu,
    Count,
};
inline constexpr size_t SwitchCount = static_cast<size_t>(Switch::Count);
[[nodiscard]] std::string_view SwitchName(Switch which);
using SwitchValues = std::array<std::optional<bool>, SwitchCount>;
void SetSwitches(const SwitchValues& values);
[[nodiscard]] SwitchValues GetSwitches();
[[nodiscard]] u64 SwitchGeneration();
struct AppliedSwitches {
    bool known{};
    u64 generation{};
    std::array<bool, SwitchCount> values{};
};
void PublishAppliedSwitches(const AppliedSwitches& applied);
[[nodiscard]] AppliedSwitches GetAppliedSwitches();

}
