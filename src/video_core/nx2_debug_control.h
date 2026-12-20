// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <chrono>
#include <filesystem>
#include <future>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "common/common_types.h"

namespace VideoCore::Nx2Debug {

enum class Consumer { EmulatedGpu, Nvn };

using ConsumerResolver = Consumer (*)();

struct Submission {
    u64 ticket{};
    std::string error;
};

struct CaptureRequest {
    u64 ticket{};
    std::filesystem::path directory;
    bool sampled{};
    bool buffers{};
    u64 sampled_max_bytes{};
    std::vector<u32> sampled_tics;
};

struct CaptureResult {
    std::string error;
    Consumer consumer{Consumer::EmulatedGpu};
};

struct GpuReadRequest {
    u64 ticket{};
    u64 gpu_address{};
    u64 size{};
};

struct GpuReadResult {
    std::vector<u8> bytes;
    u64 address_space{};
    std::string error;
    std::string source;
    Consumer consumer{Consumer::EmulatedGpu};
};

struct RejectChange {
    u64 generation;
    bool unrejected;
};

struct AstcFusionResult {
    bool supported;
    bool enabled;
    size_t marked_for_refresh;
};

struct AstcFusionRequest {
    std::optional<bool> enable;
    std::promise<AstcFusionResult> result;
};

void BeginSession();
void EndSession();

void SetConsumerResolver(ConsumerResolver resolver);
void RegisterConsumer(Consumer consumer);
void UnregisterConsumer(Consumer consumer);
[[nodiscard]] std::optional<Consumer> RoutedConsumer();
[[nodiscard]] bool ConsumerRegistered(Consumer consumer);

class ConsumerScope {
public:
    explicit ConsumerScope(Consumer consumer_) : consumer{consumer_} {
        RegisterConsumer(consumer);
    }
    ~ConsumerScope() {
        UnregisterConsumer(consumer);
    }
    ConsumerScope(const ConsumerScope&) = delete;
    ConsumerScope& operator=(const ConsumerScope&) = delete;

private:
    Consumer consumer;
};

[[nodiscard]] bool HasRequests() noexcept;

[[nodiscard]] std::future<AstcFusionResult> RequestAstcFusion(std::optional<bool> enable);
[[nodiscard]] std::optional<AstcFusionRequest> TakeAstcFusion();

[[nodiscard]] Submission RequestCapture(CaptureRequest request);
void CancelCapture(u64 ticket);
[[nodiscard]] std::optional<CaptureResult> WaitCapture(u64 ticket,
                                                       std::chrono::milliseconds timeout);
[[nodiscard]] std::optional<CaptureRequest> TakeCapture(Consumer consumer);
[[nodiscard]] bool CaptureLive(u64 ticket);
void FinishCapture(u64 ticket, CaptureResult result);

[[nodiscard]] Submission RequestGpuRead(GpuReadRequest request);
void CancelGpuRead(u64 ticket);
[[nodiscard]] std::optional<GpuReadResult> WaitGpuRead(u64 ticket,
                                                       std::chrono::milliseconds timeout);
[[nodiscard]] std::optional<GpuReadRequest> TakeGpuRead(Consumer consumer);
void FinishGpuRead(u64 ticket, GpuReadResult result);

u64 SetRejected(std::span<const u64> hashes, bool rejected);
[[nodiscard]] std::vector<u64> RejectedHashes();
[[nodiscard]] bool IsRejected(u64 hash);
[[nodiscard]] bool AnyRejected() noexcept;
[[nodiscard]] std::optional<RejectChange> TakeRejectChange();
void NoteRejectApplied(u64 generation);
void NoteUnrejectApplied();
[[nodiscard]] u64 UnrejectEpoch() noexcept;
[[nodiscard]] bool WaitRejectApplied(u64 generation, std::chrono::milliseconds timeout);

}
