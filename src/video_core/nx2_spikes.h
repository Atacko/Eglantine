// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include "common/common_types.h"

namespace VideoCommon::Nx2Spikes {

using Clock = std::chrono::steady_clock;

[[nodiscard]] bool Enabled();

void SetEnabled(bool enabled);

void Configure(double min_ms, double ratio);

void OnPresent(Clock::time_point entered, Clock::time_point waited, Clock::time_point composited,
               Clock::time_point paced);

enum class Event : u32 {
    DriverBuild,
    DriverCompile,
    RuntimePipeline,
    DrawSkipped,
    CpuWriteSlowPath,
    CpuWriteInvalidate,
    CpuWriteLockWait,
    ProtectChange,
    ReadTrapHit,
    JitCompile,
    JitFastmemRecompile,
    JitInvalidate,
    JitClear,
    JitCacheFull,
    JitCompileOtherCore,
    JitCompileSameCore,
    JitCompileSameDescriptor,
    Svc,
    SvcSleep,
    SvcWaitSync,
    SvcMutexCondvar,
    SvcAddressArbiter,
    SvcIpc,
    Count,
};

[[nodiscard]] bool Counting();

void Note(Event event, Clock::duration time = {}, u64 amount = 0);

void SetPolled(Event event, u64 (*count)(), u64 (*ns)());

struct GuestThreadTicks {
    u64 id{};
    u64 ticks{};
    s32 core{};
};

struct GuestThreadSource {
    bool (*read)(void* user, std::vector<GuestThreadTicks>& threads, u64& clock){};
    std::string (*name)(void* user, u64 id){};
    void* user{};
};

void SetGuestThreadSource(GuestThreadSource source);

struct ZoneTime {
    std::string zone;
    double ms{};
    u64 calls{};
};

struct GpuThreadTimes {
    std::string thread;
    std::vector<ZoneTime> zones;
    std::vector<std::pair<std::string, u64>> counters;
};

struct HostThreadTimes {
    std::string name;
    int tid{};
    double cpu_ms{};
    double run_queue_ms{};
};

struct EventTimes {
    std::string event;
    u64 count{};
    double ms{};
    u64 amount{};
    const char* unit{};
};

struct GuestThreadTimes {
    u64 id{};
    std::string name;
    s32 core{};
    double cpu_ms{};
};

struct Spike {
    u64 number{};
    u64 present{};
    double at_s{};
    double frame_ms{};
    double median_ms{};
    double game_ms{};
    double fence_ms{};
    double composite_ms{};
    double pace_ms{};
    std::vector<GpuThreadTimes> gpu;
    bool host_sampled{};
    double host_span_ms{};
    std::vector<HostThreadTimes> host;
    u64 minor_faults{};
    u64 major_faults{};
    u64 read_kib{};
    std::vector<EventTimes> events;
    std::vector<GuestThreadTimes> guest;
    std::vector<std::string> log;
};

struct Report {
    bool enabled{};
    double min_ms{};
    double ratio{};
    u64 presents{};
    double median_ms{};
    u64 spikes{};
    std::vector<Spike> recent;
    std::vector<Spike> worst;
};

[[nodiscard]] Report Read(size_t limit);

struct WindowReport {
    double seconds{};
    std::vector<EventTimes> events;
    std::vector<GuestThreadTimes> guest;
    bool host_sampled{};
    std::vector<HostThreadTimes> host;
    u64 minor_faults{};
    u64 major_faults{};
    u64 read_kib{};
};

class Window {
public:
    Window();
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    [[nodiscard]] WindowReport Finish(size_t max_threads = 12);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

void Clear();

[[nodiscard]] std::string Summary(const Spike& spike);

}
