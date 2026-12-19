// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>

#include "video_core/nx2_debug_control.h"

namespace VideoCore::Nx2Debug {
namespace {

struct State {
    std::mutex mutex;
    std::condition_variable changed;
    u64 next_ticket{1};
    std::deque<CaptureRequest> captures;
    std::unordered_map<u64, Consumer> active_captures;
    std::unordered_map<u64, CaptureResult> finished;
    std::deque<GpuReadRequest> gpu_reads;
    std::unordered_map<u64, Consumer> active_reads;
    std::unordered_map<u64, GpuReadResult> gpu_read_results;
    std::deque<AstcFusionRequest> astc_fusion;
    std::array<u32, 2> registered{};
    ConsumerResolver resolver{};
    std::vector<u64> rejected;
    u64 reject_generation{};
    u64 applied_generation{};
    bool reject_pending{};
    bool unrejected{};
    bool open{};
};

State state;
std::atomic<bool> pending{};
std::atomic<bool> any_rejected{};
std::atomic<u64> unreject_epoch{};

size_t Index(Consumer consumer) {
    return consumer == Consumer::Nvn ? 1 : 0;
}

const char* ConsumerName(Consumer consumer) {
    return consumer == Consumer::Nvn ? "VTX-HLE (NVN)" : "emulated GPU";
}

void UpdatePending() {
    pending.store(!state.captures.empty() || !state.gpu_reads.empty() || state.reject_pending ||
                      !state.astc_fusion.empty(),
                  std::memory_order_relaxed);
}

std::optional<Consumer> RouteLocked() {
    const Consumer preferred = state.resolver ? state.resolver() : Consumer::EmulatedGpu;
    if (state.registered[Index(preferred)] != 0) {
        return preferred;
    }
    const Consumer other =
        preferred == Consumer::Nvn ? Consumer::EmulatedGpu : Consumer::Nvn;
    if (state.registered[Index(other)] != 0) {
        return other;
    }
    return std::nullopt;
}

std::string SubmitErrorLocked() {
    if (!state.open) {
        return "the debug session is closed";
    }
    if (!RouteLocked()) {
        return "no Vulkan renderer is running to service the request";
    }
    return {};
}

void ClearRequestsLocked() {
    state.captures.clear();
    state.active_captures.clear();
    state.finished.clear();
    state.gpu_reads.clear();
    state.active_reads.clear();
    state.gpu_read_results.clear();
    state.astc_fusion.clear();
    state.reject_pending = false;
    state.unrejected = false;
}

}

void BeginSession() {
    std::scoped_lock lock{state.mutex};
    ClearRequestsLocked();
    state.rejected.clear();
    state.applied_generation = state.reject_generation;
    state.open = true;
    any_rejected.store(false, std::memory_order_relaxed);
    UpdatePending();
}

void EndSession() {
    {
        std::scoped_lock lock{state.mutex};
        state.open = false;
        ClearRequestsLocked();
        UpdatePending();
    }
    state.changed.notify_all();
}

void SetConsumerResolver(ConsumerResolver resolver) {
    std::scoped_lock lock{state.mutex};
    state.resolver = resolver;
}

void RegisterConsumer(Consumer consumer) {
    std::scoped_lock lock{state.mutex};
    ++state.registered[Index(consumer)];
}

void UnregisterConsumer(Consumer consumer) {
    {
        std::scoped_lock lock{state.mutex};
        u32& count = state.registered[Index(consumer)];
        if (count != 0) {
            --count;
        }
        if (count != 0) {
            return;
        }
        const std::string error = std::string{"the "} + ConsumerName(consumer) +
                                  " renderer stopped before the request finished";
        for (auto it = state.active_captures.begin(); it != state.active_captures.end();) {
            if (it->second == consumer) {
                state.finished.insert_or_assign(it->first,
                                                CaptureResult{.error = error, .consumer = consumer});
                it = state.active_captures.erase(it);
            } else {
                ++it;
            }
        }
        for (auto it = state.active_reads.begin(); it != state.active_reads.end();) {
            if (it->second == consumer) {
                GpuReadResult result{};
                result.error = error;
                result.consumer = consumer;
                state.gpu_read_results.insert_or_assign(it->first, std::move(result));
                it = state.active_reads.erase(it);
            } else {
                ++it;
            }
        }
    }
    state.changed.notify_all();
}

std::optional<Consumer> RoutedConsumer() {
    std::scoped_lock lock{state.mutex};
    return RouteLocked();
}

bool ConsumerRegistered(Consumer consumer) {
    std::scoped_lock lock{state.mutex};
    return state.registered[Index(consumer)] != 0;
}

bool HasRequests() noexcept {
    return pending.load(std::memory_order_relaxed);
}

std::future<AstcFusionResult> RequestAstcFusion(std::optional<bool> enable) {
    std::scoped_lock lock{state.mutex};
    AstcFusionRequest request{enable, {}};
    auto result = request.result.get_future();
    if (state.open) {
        state.astc_fusion.push_back(std::move(request));
        UpdatePending();
    }
    return result;
}

std::optional<AstcFusionRequest> TakeAstcFusion() {
    std::scoped_lock lock{state.mutex};
    if (state.astc_fusion.empty()) {
        return std::nullopt;
    }
    auto request = std::move(state.astc_fusion.front());
    state.astc_fusion.pop_front();
    UpdatePending();
    return request;
}

Submission RequestCapture(CaptureRequest request) {
    std::scoped_lock lock{state.mutex};
    if (std::string error = SubmitErrorLocked(); !error.empty()) {
        return {.error = std::move(error)};
    }
    if (!state.captures.empty() || !state.active_captures.empty()) {
        return {.error = "another capture is in progress"};
    }
    request.ticket = state.next_ticket++;
    const u64 ticket = request.ticket;
    state.captures.push_back(std::move(request));
    UpdatePending();
    return {.ticket = ticket};
}

void CancelCapture(u64 ticket) {
    std::scoped_lock lock{state.mutex};
    std::erase_if(state.captures,
                  [ticket](const CaptureRequest& request) { return request.ticket == ticket; });
    state.active_captures.erase(ticket);
    state.finished.erase(ticket);
    UpdatePending();
}

std::optional<CaptureResult> WaitCapture(u64 ticket, std::chrono::milliseconds timeout) {
    std::unique_lock lock{state.mutex};
    state.changed.wait_for(lock, timeout,
                           [ticket] { return !state.open || state.finished.contains(ticket); });
    const auto it = state.finished.find(ticket);
    if (!state.open || it == state.finished.end()) {
        return std::nullopt;
    }
    CaptureResult result = std::move(it->second);
    state.finished.erase(it);
    return result;
}

std::optional<CaptureRequest> TakeCapture(Consumer consumer) {
    std::scoped_lock lock{state.mutex};
    if (!state.open || state.captures.empty() || RouteLocked() != consumer) {
        return std::nullopt;
    }
    CaptureRequest request = std::move(state.captures.front());
    state.captures.pop_front();
    state.active_captures.insert_or_assign(request.ticket, consumer);
    UpdatePending();
    return request;
}

bool CaptureLive(u64 ticket) {
    std::scoped_lock lock{state.mutex};
    return state.open && state.active_captures.contains(ticket);
}

void FinishCapture(u64 ticket, CaptureResult result) {
    {
        std::scoped_lock lock{state.mutex};
        const auto it = state.active_captures.find(ticket);
        if (!state.open || it == state.active_captures.end()) {
            return;
        }
        result.consumer = it->second;
        state.active_captures.erase(it);
        state.finished.insert_or_assign(ticket, std::move(result));
    }
    state.changed.notify_all();
}

Submission RequestGpuRead(GpuReadRequest request) {
    std::scoped_lock lock{state.mutex};
    if (std::string error = SubmitErrorLocked(); !error.empty()) {
        return {.error = std::move(error)};
    }
    request.ticket = state.next_ticket++;
    state.gpu_reads.push_back(request);
    UpdatePending();
    return {.ticket = request.ticket};
}

void CancelGpuRead(u64 ticket) {
    std::scoped_lock lock{state.mutex};
    std::erase_if(state.gpu_reads,
                  [ticket](const GpuReadRequest& request) { return request.ticket == ticket; });
    state.active_reads.erase(ticket);
    state.gpu_read_results.erase(ticket);
    UpdatePending();
}

std::optional<GpuReadResult> WaitGpuRead(u64 ticket, std::chrono::milliseconds timeout) {
    std::unique_lock lock{state.mutex};
    state.changed.wait_for(lock, timeout, [ticket] {
        return !state.open || state.gpu_read_results.contains(ticket);
    });
    const auto it = state.gpu_read_results.find(ticket);
    if (!state.open || it == state.gpu_read_results.end()) {
        return std::nullopt;
    }
    GpuReadResult result = std::move(it->second);
    state.gpu_read_results.erase(it);
    return result;
}

std::optional<GpuReadRequest> TakeGpuRead(Consumer consumer) {
    std::scoped_lock lock{state.mutex};
    if (!state.open || state.gpu_reads.empty() || RouteLocked() != consumer) {
        return std::nullopt;
    }
    const GpuReadRequest request = state.gpu_reads.front();
    state.gpu_reads.pop_front();
    state.active_reads.insert_or_assign(request.ticket, consumer);
    UpdatePending();
    return request;
}

void FinishGpuRead(u64 ticket, GpuReadResult result) {
    {
        std::scoped_lock lock{state.mutex};
        const auto it = state.active_reads.find(ticket);
        if (!state.open || it == state.active_reads.end()) {
            return;
        }
        result.consumer = it->second;
        state.active_reads.erase(it);
        state.gpu_read_results.insert_or_assign(ticket, std::move(result));
    }
    state.changed.notify_all();
}

u64 SetRejected(std::span<const u64> hashes, bool rejected) {
    std::scoped_lock lock{state.mutex};
    bool changed = false;
    for (const u64 hash : hashes) {
        const auto it = std::ranges::find(state.rejected, hash);
        if (rejected && it == state.rejected.end()) {
            state.rejected.push_back(hash);
            changed = true;
        } else if (!rejected && it != state.rejected.end()) {
            state.rejected.erase(it);
            state.unrejected = true;
            changed = true;
        }
    }
    any_rejected.store(!state.rejected.empty(), std::memory_order_relaxed);
    if (changed) {
        ++state.reject_generation;
        state.reject_pending = true;
        UpdatePending();
    }
    return state.reject_generation;
}

std::vector<u64> RejectedHashes() {
    std::scoped_lock lock{state.mutex};
    return state.rejected;
}

bool IsRejected(u64 hash) {
    if (!any_rejected.load(std::memory_order_relaxed)) {
        return false;
    }
    std::scoped_lock lock{state.mutex};
    return std::ranges::find(state.rejected, hash) != state.rejected.end();
}

bool AnyRejected() noexcept {
    return any_rejected.load(std::memory_order_relaxed);
}

std::optional<RejectChange> TakeRejectChange() {
    std::scoped_lock lock{state.mutex};
    if (!state.reject_pending) {
        return std::nullopt;
    }
    const RejectChange change{.generation = state.reject_generation,
                              .unrejected = state.unrejected};
    state.reject_pending = false;
    state.unrejected = false;
    UpdatePending();
    return change;
}

void NoteRejectApplied(u64 generation) {
    {
        std::scoped_lock lock{state.mutex};
        state.applied_generation = (std::max)(state.applied_generation, generation);
    }
    state.changed.notify_all();
}

void NoteUnrejectApplied() {
    unreject_epoch.fetch_add(1, std::memory_order_release);
}

u64 UnrejectEpoch() noexcept {
    return unreject_epoch.load(std::memory_order_acquire);
}

bool WaitRejectApplied(u64 generation, std::chrono::milliseconds timeout) {
    std::unique_lock lock{state.mutex};
    return state.changed.wait_for(lock, timeout, [generation] {
        return !state.open || state.applied_generation >= generation;
    }) && state.applied_generation >= generation;
}

}
