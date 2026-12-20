// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <tuple>

#include <fmt/format.h>

#include "common/fs/file.h"
#include "video_core/nvn_draw_probe.h"

namespace VideoCommon::NvnDrawProbe {

namespace Detail {
std::atomic<bool> g_active{false};
}

namespace {

using Key = std::tuple<std::array<u64, StageCount>, u32, bool, bool, bool>;

struct Tally {
    std::map<Key, Row> rows;
    u64 draws{};
    u64 skipped{};
    std::map<u64, DispatchRow> dispatch_rows;
    u64 dispatches{};
    u64 skipped_dispatches{};
};

enum class FramePhase { Idle, Waiting, Collecting, Done };

struct FrameSlot {
    u64 token{};
    FramePhase phase{FramePhase::Idle};
    Tally tally;
    Census result;
};

struct State {
    std::mutex mutex;
    u32 census_presents_left{};
    bool census_partial{};
    Tally current;
    Census last;
    FrameSlot frame;
    u64 frame_tokens{};
    u64 presents{};
    std::vector<u64> skip;
    SkipMode skip_mode{SkipMode::Skip};
    SkipRange skip_range{};
    u32 skip_ordinal{};
    u32 dump_ordinal{};
    bool dump_wait{};
    DumpState dump;
    std::string dump_directory;
    std::string dump_path;
    u32 dump_claimed{};
    u64 dump_generation{};
};

State& S() {
    static State state;
    return state;
}

bool DumpWanted(const State& s) {
    return s.dump.armed && s.dump_claimed < s.dump.count && s.dump.error.empty();
}

bool FrameCollecting(const State& s) {
    return s.frame.phase == FramePhase::Waiting || s.frame.phase == FramePhase::Collecting;
}

void UpdateActiveLocked(State& s) {
    const bool active = s.census_presents_left != 0 || !s.skip.empty() ||
                        s.skip_mode == SkipMode::Only || DumpWanted(s) || FrameCollecting(s);
    Detail::g_active.store(active, std::memory_order_relaxed);
}

std::optional<DumpTicket> ClaimDumpLocked(State& s, const char* kind) {
    if (s.dump_claimed == 0) {
        s.dump.kind = kind;
        s.dump_path = fmt::format("{}/nvn-{}-dump-{:016x}-p{}.txt", s.dump_directory, kind,
                                  s.dump.hash, s.presents);
    } else if (s.dump.kind != kind) {
        return std::nullopt;
    }
    DumpTicket ticket{s.dump_path, s.dump_claimed++, s.dump.count, s.dump_generation};
    UpdateActiveLocked(s);
    return ticket;
}

bool Matches(const std::vector<u64>& set, const DrawInfo& info) {
    for (const u64 hash : info.hashes) {
        if (hash != 0 && std::find(set.begin(), set.end(), hash) != set.end()) {
            return true;
        }
    }
    return false;
}

void ClearCurrentLocked(State& s) {
    s.current = {};
}

void AddDraw(Tally& tally, const DrawInfo& info, bool skip) {
    const Key key{info.hashes, info.mode, info.indexed, info.indirect, info.mesh};
    auto [it, inserted] = tally.rows.try_emplace(key);
    Row& row = it->second;
    if (inserted) {
        row.first = info;
    }
    ++row.draws;
    row.elements += info.count;
    row.skipped += skip ? 1 : 0;
    ++tally.draws;
    tally.skipped += skip ? 1 : 0;
}

void AddDispatch(Tally& tally, const DispatchInfo& info, bool skip) {
    DispatchRow& row = tally.dispatch_rows[info.hash];
    row.hash = info.hash;
    ++row.count;
    if (info.indirect) {
        ++row.indirect;
    } else {
        row.groups += u64{info.groups[0]} * info.groups[1] * info.groups[2];
    }
    row.skipped += skip ? 1 : 0;
    ++tally.dispatches;
    tally.skipped_dispatches += skip ? 1 : 0;
}

Census TakeTally(Tally& tally, u64 present) {
    Census census;
    census.present = present;
    census.draws = tally.draws;
    census.skipped = tally.skipped;
    census.rows.reserve(tally.rows.size());
    for (auto& [key, row] : tally.rows) {
        census.rows.push_back(std::move(row));
    }
    std::sort(census.rows.begin(), census.rows.end(),
              [](const Row& a, const Row& b) { return a.draws > b.draws; });
    census.dispatches = tally.dispatches;
    census.skipped_dispatches = tally.skipped_dispatches;
    census.dispatch_rows.reserve(tally.dispatch_rows.size());
    for (const auto& [hash, row] : tally.dispatch_rows) {
        census.dispatch_rows.push_back(row);
    }
    std::stable_sort(census.dispatch_rows.begin(), census.dispatch_rows.end(),
                     [](const DispatchRow& a, const DispatchRow& b) { return a.count > b.count; });
    tally = {};
    return census;
}

}

bool OnDraw(const DrawInfo& info) {
    State& s = S();
    std::scoped_lock lock{s.mutex};
    bool skip = false;
    if (s.skip_mode == SkipMode::Only) {
        skip = !Matches(s.skip, info);
    } else if (!s.skip.empty() && Matches(s.skip, info)) {
        const u32 ordinal = s.skip_ordinal++;
        skip = ordinal >= s.skip_range.first && ordinal < s.skip_range.end;
    }
    if (s.census_presents_left != 0) {
        AddDraw(s.current, info, skip);
    }
    if (s.frame.phase == FramePhase::Collecting) {
        AddDraw(s.frame.tally, info, skip);
    }
    return skip;
}

bool OnDispatch(const DispatchInfo& info) {
    State& s = S();
    std::scoped_lock lock{s.mutex};
    const bool skip =
        info.hash != 0 && std::find(s.skip.begin(), s.skip.end(), info.hash) != s.skip.end();
    if (s.census_presents_left != 0) {
        AddDispatch(s.current, info, skip);
    }
    if (s.frame.phase == FramePhase::Collecting) {
        AddDispatch(s.frame.tally, info, skip);
    }
    return skip;
}

void OnPresent() {
    State& s = S();
    std::scoped_lock lock{s.mutex};
    ++s.presents;
    s.skip_ordinal = 0;
    s.dump_ordinal = 0;
    s.dump_wait = false;
    if (s.frame.phase == FramePhase::Collecting) {
        s.frame.result = TakeTally(s.frame.tally, s.presents);
        s.frame.phase = FramePhase::Done;
        UpdateActiveLocked(s);
    } else if (s.frame.phase == FramePhase::Waiting) {
        s.frame.tally = {};
        s.frame.phase = FramePhase::Collecting;
    }
    if (s.census_presents_left == 0) {
        return;
    }
    if (s.census_partial) {
        s.census_partial = false;
        ClearCurrentLocked(s);
        return;
    }
    s.last = TakeTally(s.current, s.presents);
    --s.census_presents_left;
    UpdateActiveLocked(s);
}

std::optional<DumpTicket> DumpRequested(const DrawInfo& info) {
    State& s = S();
    std::scoped_lock lock{s.mutex};
    if (!DumpWanted(s) ||
        std::find(info.hashes.begin(), info.hashes.end(), s.dump.hash) == info.hashes.end()) {
        return std::nullopt;
    }
    const u32 ordinal = s.dump_ordinal++;
    if (s.dump_wait) {
        return std::nullopt;
    }
    auto ticket = ClaimDumpLocked(s, "draw");
    if (ticket) {
        ticket->ordinal = ordinal;
    }
    return ticket;
}

std::optional<DumpTicket> DumpRequested(const DispatchInfo& info) {
    State& s = S();
    std::scoped_lock lock{s.mutex};
    if (!DumpWanted(s) || info.hash != s.dump.hash) {
        return std::nullopt;
    }
    return ClaimDumpLocked(s, "dispatch");
}

void WriteDump(const DumpTicket& ticket, std::string_view text) {
    State& s = S();
    std::scoped_lock lock{s.mutex};
    if (ticket.generation != s.dump_generation) {
        return;
    }
    const size_t written =
        ticket.index == 0
            ? Common::FS::WriteStringToFile(ticket.path, Common::FS::FileType::BinaryFile, text)
            : Common::FS::AppendStringToFile(ticket.path, Common::FS::FileType::BinaryFile, text);
    if (written != text.size()) {
        s.dump.error = "cannot write " + ticket.path;
    } else {
        s.dump.path = ticket.path;
        ++s.dump.written;
    }
    s.dump.done = s.dump.written >= s.dump.count || !s.dump.error.empty();
    UpdateActiveLocked(s);
}

void AppendRows(std::string& text, std::span<const u8> bytes) {
    constexpr size_t Row = 16;
    size_t zero_run = 0;
    const auto flush_zeros = [&](size_t end) {
        if (zero_run == 1) {
            text += fmt::format("  {:06x}: zeros\n", end - Row);
        } else if (zero_run > 1) {
            text += fmt::format("  {:06x}..{:06x}: zeros ({} rows)\n", end - zero_run * Row,
                                end - 1, zero_run);
        }
        zero_run = 0;
    };
    for (size_t offset = 0; offset < bytes.size(); offset += Row) {
        const size_t length = (std::min)(Row, bytes.size() - offset);
        const auto row = bytes.subspan(offset, length);
        if (length == Row && std::all_of(row.begin(), row.end(), [](u8 b) { return b == 0; })) {
            ++zero_run;
            continue;
        }
        flush_zeros(offset);
        text += fmt::format("  {:06x}:", offset);
        for (size_t i = 0; i < Row; ++i) {
            text += i < length ? fmt::format(" {:02x}", row[i]) : std::string(3, ' ');
        }
        text += " | f32";
        for (size_t i = 0; i + 4 <= length; i += 4) {
            f32 value;
            std::memcpy(&value, row.data() + i, sizeof(value));
            text += fmt::format(" {:.7g}", value);
        }
        text += " | u32";
        for (size_t i = 0; i + 4 <= length; i += 4) {
            u32 value;
            std::memcpy(&value, row.data() + i, sizeof(value));
            text += fmt::format(" {}", value);
        }
        text += '\n';
    }
    flush_zeros(bytes.size() - bytes.size() % Row);
}

bool ArmCensus(u32 presents) {
    State& s = S();
    std::scoped_lock lock{s.mutex};
    const bool running = s.census_presents_left != 0;
    if (!running) {
        ClearCurrentLocked(s);
        s.census_partial = true;
    }
    s.census_presents_left = std::max(s.census_presents_left, presents);
    UpdateActiveLocked(s);
    return running;
}

Census LastCensus() {
    State& s = S();
    std::scoped_lock lock{s.mutex};
    return s.last;
}

u64 ArmFrameCensus() {
    State& s = S();
    std::scoped_lock lock{s.mutex};
    s.frame = FrameSlot{.token = ++s.frame_tokens, .phase = FramePhase::Waiting};
    UpdateActiveLocked(s);
    return s.frame.token;
}

FrameCensus TakeFrameCensus(u64 token, Census& out) {
    State& s = S();
    std::scoped_lock lock{s.mutex};
    if (token == 0 || s.frame.token != token) {
        return FrameCensus::Gone;
    }
    if (s.frame.phase != FramePhase::Done) {
        return FrameCensus::Pending;
    }
    out = std::move(s.frame.result);
    s.frame = {};
    UpdateActiveLocked(s);
    return FrameCensus::Ready;
}

bool FrameCensusCollecting(u64 token) {
    State& s = S();
    std::scoped_lock lock{s.mutex};
    return token != 0 && s.frame.token == token && s.frame.phase == FramePhase::Collecting;
}

void CancelFrameCensus(u64 token) {
    State& s = S();
    std::scoped_lock lock{s.mutex};
    if (token != 0 && s.frame.token == token) {
        s.frame = {};
        UpdateActiveLocked(s);
    }
}

void Reset() {
    State& s = S();
    std::scoped_lock lock{s.mutex};
    s.census_presents_left = 0;
    s.census_partial = false;
    ClearCurrentLocked(s);
    s.last = {};
    s.frame = {};
    s.skip.clear();
    s.skip_mode = SkipMode::Skip;
    s.skip_range = {};
    s.dump = {};
    s.dump_directory.clear();
    s.dump_path.clear();
    s.dump_claimed = 0;
    ++s.dump_generation;
    UpdateActiveLocked(s);
    SetSwitches({});
}

void SetSkip(std::vector<u64> hashes, SkipMode mode) {
    State& s = S();
    std::scoped_lock lock{s.mutex};
    std::sort(hashes.begin(), hashes.end());
    hashes.erase(std::unique(hashes.begin(), hashes.end()), hashes.end());
    s.skip = std::move(hashes);
    s.skip_mode = mode;
    UpdateActiveLocked(s);
}

void SetSkipRange(SkipRange range) {
    State& s = S();
    std::scoped_lock lock{s.mutex};
    s.skip_range = range;
}

SkipRange GetSkipRange() {
    State& s = S();
    std::scoped_lock lock{s.mutex};
    return s.skip_range;
}

void GetSkip(std::vector<u64>& hashes, SkipMode& mode) {
    State& s = S();
    std::scoped_lock lock{s.mutex};
    hashes = s.skip;
    mode = s.skip_mode;
}

void ArmDump(u64 hash, std::string directory, u32 count) {
    State& s = S();
    std::scoped_lock lock{s.mutex};
    s.dump = DumpState{.armed = true, .hash = hash, .count = std::clamp(count, 1u, MaxDumpCount)};
    s.dump_directory = std::move(directory);
    s.dump_path.clear();
    s.dump_claimed = 0;
    s.dump_wait = true;
    ++s.dump_generation;
    UpdateActiveLocked(s);
}

DumpState GetDump() {
    State& s = S();
    std::scoped_lock lock{s.mutex};
    return s.dump;
}

namespace {
struct SwitchState {
    std::mutex mutex;
    SwitchValues values{};
    AppliedSwitches applied{};
};

SwitchState& Switches() {
    static SwitchState state;
    return state;
}

std::atomic<u64> g_switch_generation{0};
}

std::string_view SwitchName(Switch which) {
    switch (which) {
    case Switch::VtxMirror:
        return "vtx_mirror";
    case Switch::VtxCov:
        return "vtxcov";
    case Switch::VertexStage:
        return "vertex_stage";
    case Switch::IndexStage:
        return "index_stage";
    case Switch::MirrorHashAlways:
        return "mirror_hash_always";
    case Switch::TexHashAlways:
        return "tex_hash_always";
    case Switch::ConditionPrefetch:
        return "condition_prefetch";
    case Switch::RelaxDepthEqual:
        return "relax_depth_equal";
    case Switch::UboMirror:
        return "ubo_mirror";
    case Switch::UboSnapshotAll:
        return "ubo_snapshot_all";
    case Switch::MkwLazyRaw:
        return "mkw_lazy_raw";
    case Switch::StorageSnapshot:
        return "storage_snapshot";
    case Switch::SubmitHashes:
        return "submit_hashes";
    case Switch::SyncReplay:
        return "sync_replay";
    case Switch::StorageMirror:
        return "storage_mirror";
    case Switch::StateCache:
        return "state_cache";
    case Switch::SyncGpu:
        return "sync_gpu";
    case Switch::Count:
        break;
    }
    return {};
}

void SetSwitches(const SwitchValues& values) {
    SwitchState& s = Switches();
    std::scoped_lock lock{s.mutex};
    s.values = values;
    g_switch_generation.fetch_add(1, std::memory_order_release);
}

SwitchValues GetSwitches() {
    SwitchState& s = Switches();
    std::scoped_lock lock{s.mutex};
    return s.values;
}

u64 SwitchGeneration() {
    return g_switch_generation.load(std::memory_order_acquire);
}

void PublishAppliedSwitches(const AppliedSwitches& applied) {
    SwitchState& s = Switches();
    std::scoped_lock lock{s.mutex};
    s.applied = applied;
}

AppliedSwitches GetAppliedSwitches() {
    SwitchState& s = Switches();
    std::scoped_lock lock{s.mutex};
    return s.applied;
}

}
