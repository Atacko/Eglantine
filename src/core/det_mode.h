// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>
#include <optional>
#include <stop_token>
#include <string>

#include "common/common_types.h"

namespace Core {
class System;
}

namespace Core::Det {

extern const bool g_mode_requested;

extern std::atomic<bool> g_mode_active;

bool ModeEligible();

inline bool ModeActive() {
    return g_mode_active.load(std::memory_order_relaxed);
}

std::optional<s64> WallSeconds(Core::System& system);

void ActivateMode(bool multicore);

void Shutdown();

void DeferToCpuThread(std::function<void()>&& task);

void DeferToBoundary(std::function<void()>&& task);

void RunDeferred();

std::optional<std::chrono::steady_clock::time_point> BoundaryDeadline();

void NoteBoundaryStall();

u64 NextThreadSeed();

bool HostRequestQueued(const void* request, u64 client_thread_id);

bool HostReplyReady(const void* request, std::function<void()>&& apply);

void HostRequestDone(const void* request);

u32 HostRequestsInFlight();

bool HostRequestsUnresolved();

bool RepliesHeld();

void ServiceHeldReplies(Core::System& system);

void ApplyHostReplies(Core::System& system);

void NoteHostSchedule(const std::string& name, s64 at_ns);

std::string DescribeHostRequests(Core::System& system);

void SetCurrentHostClient(u64 client_thread_id, const char* service = nullptr, u32 command = 0);

bool DeferReplyWrite(std::function<void()>&& write);

std::optional<s64> CurrentRequestTimeNs();

bool PaceCurrentReply(s64& next_free_ns, s64 delay_ns);

struct WaitStats {
    u64 waits;
    u64 wait_us;
    u64 stalls;
};
WaitStats GetWaitStats();

void MarkCpuThread(Core::System& system);

bool OnCpuThread();

void CpuHeartbeat();

u64 HostWakeCount();

void SetThreadTag(const char* tag);

void OnHostInterrupt(std::size_t core);

extern std::atomic<bool> g_gpu_gate;

inline bool GpuGateArmed() {
    return g_gpu_gate.load(std::memory_order_relaxed);
}

bool GpuWindow(Core::System& system, const char* site);

inline void GpuWaitPoint(Core::System& system, const char* site) {
    if (GpuGateArmed() && OnCpuThread()) {
        GpuWindow(system, site);
    }
}

void GpuNotePush();
void GpuNotePop();
void GpuNoteResume();
bool GpuGateEnter(const std::stop_token& stop);
void GpuQuiescent(bool pending_channels);
void GpuThreadStopped();

}
