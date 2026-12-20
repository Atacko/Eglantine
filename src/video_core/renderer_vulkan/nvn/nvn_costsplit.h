// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later


#pragma once

#include <array>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/common_types.h"

namespace Vulkan::Nvn::CostSplit {

enum class Class : u8 {
    Depth,
    Color,
    Compute,
    Program,
    All,
};

enum class Mode : u8 {
    Base,
    NoInst,
    NoRaster,
    Vram,
    Tri3,
    NoBind,
    NoGroups,
    OneGroup,
    VramUbo,
    VramVtx,
    VramSsbo,
    Count,
};
inline constexpr size_t MODE_COUNT = static_cast<size_t>(Mode::Count);

inline constexpr u64 DEFAULT_PERIOD = 600;
inline constexpr u64 MIN_PERIOD = 120;
inline constexpr u64 WARMUP = 60;

[[nodiscard]] const char* ClassName(Class cls) noexcept;
[[nodiscard]] const char* ModeName(Mode mode) noexcept;
[[nodiscard]] bool AppliesToDraws(Mode mode) noexcept;
[[nodiscard]] bool AppliesToDispatches(Mode mode) noexcept;

struct Config {
    Class cls{Class::Depth};
    u64 program{};
    u64 start{};
    u64 period{DEFAULT_PERIOD};
    std::vector<Mode> modes;
};

[[nodiscard]] std::optional<Config> Parse(std::string_view text, std::string& error);

[[nodiscard]] std::string ClassLabel(const Config& config);

struct Slot {
    u64 index{};
    Mode mode{Mode::Base};
    bool measured{};
    u64 first_present{};
};

[[nodiscard]] std::optional<Slot> SlotAt(const Config& config, u64 presents) noexcept;

[[nodiscard]] bool DrawInClass(const Config& config, u32 color_targets, bool depth_target,
                               std::span<const u64> stage_hashes) noexcept;
[[nodiscard]] bool DispatchInClass(const Config& config, u64 program) noexcept;
[[nodiscard]] inline bool NeedsPrograms(const Config& config) noexcept {
    return config.cls == Class::Program;
}

[[nodiscard]] constexpr u32 Instances(Mode mode, u32 instances) noexcept {
    return mode == Mode::NoInst ? 0u : instances;
}
[[nodiscard]] constexpr u32 VertexCount(Mode mode, u32 count) noexcept {
    return mode == Mode::Tri3 && count > 3 ? 3u : count;
}
[[nodiscard]] constexpr std::array<u32, 3> Groups(Mode mode, std::array<u32, 3> groups) noexcept {
    return mode == Mode::NoGroups   ? std::array<u32, 3>{0, 0, 0}
           : mode == Mode::OneGroup ? std::array<u32, 3>{1, 1, 1}
                                    : groups;
}

enum class Placement : u8 {
    None,
    Imported,
    Mirror,
    Device,
    Virtual,
    Arena,
    Count,
};
inline constexpr size_t PLACEMENT_COUNT = static_cast<size_t>(Placement::Count);
[[nodiscard]] Placement PlacementOfBacking(u32 backing) noexcept;

enum class Data : u8 { Uniform, Vertex, Index, Storage, Count };
inline constexpr size_t DATA_COUNT = static_cast<size_t>(Data::Count);

[[nodiscard]] constexpr bool CopiesToRing(Mode mode, Data data) noexcept {
    switch (mode) {
    case Mode::Vram:
        return true;
    case Mode::VramUbo:
        return data == Data::Uniform;
    case Mode::VramVtx:
        return data == Data::Vertex || data == Data::Index;
    case Mode::VramSsbo:
        return data == Data::Storage;
    default:
        return false;
    }
}

struct Tally {
    std::array<std::array<u64, PLACEMENT_COUNT>, DATA_COUNT> count{};
    std::array<u64, DATA_COUNT> bytes{};
    u64 copied{};
    u64 ring_bytes{};
    u64 clamped{};

    void Note(Data data, Placement placement, u64 size) noexcept {
        ++count[static_cast<size_t>(data)][static_cast<size_t>(placement)];
        bytes[static_cast<size_t>(data)] += size;
    }
    void Merge(const Tally& other) noexcept;
    [[nodiscard]] u64 Bindings(Data data) const noexcept;
};

struct Stats {
    u64 frames{};
    double busy_ns{};
    double class_ns{};
    u64 passes{};
    u64 draws{};
    u64 dispatches{};
    double cpu_ns{};
    Tally tally;

    void Merge(const Stats& other) noexcept;
};

[[nodiscard]] std::string FormatLine(const Config& config, Mode mode, const Stats& stats,
                                     const std::optional<Slot>& slot);
[[nodiscard]] std::string FormatTally(const Config& config, Mode mode, const Stats& stats,
                                      const std::optional<Slot>& slot, std::string_view ring);

class Recorder {
public:
    explicit Recorder(Config config);

    [[nodiscard]] const Config& GetConfig() const noexcept {
        return config;
    }

    [[nodiscard]] const std::optional<Slot>& Current() const noexcept {
        return current;
    }
    [[nodiscard]] Stats& Pending() noexcept {
        return pending;
    }
    void OnPresent(u64 presents);
    void SetRing(std::string_view kind);

    void AddGpu(u64 slot, bool present, double busy_ns, double class_ns, u64 passes);
    void ReportFinished(u64 slot);
    void ReportRun();

    void SetSink(void (*sink)(void* user, const std::string& line), void* user) {
        sink_fn = sink;
        sink_user = user;
    }

private:
    struct SlotStats {
        Slot slot;
        Stats stats;
    };
    void Emit(const std::string& line);
    void ReportSlot(const SlotStats& entry);
    void ReportTotals();

    const Config config;
    std::optional<Slot> current;
    Stats pending;
    std::mutex mutex;
    std::map<u64, SlotStats> slots;
    std::array<Stats, MODE_COUNT> run{};
    std::string ring{"none"};
    void (*sink_fn)(void*, const std::string&){};
    void* sink_user{};
};

}
