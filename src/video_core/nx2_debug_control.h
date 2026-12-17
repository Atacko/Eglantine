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

struct CaptureRequest {
    u64 id;
    std::filesystem::path directory;
    bool sampled;
    bool buffers;
    u64 sampled_max_bytes{};
    std::vector<u32> sampled_tics;
};

struct CaptureResult {
    std::string error;
};

struct GpuReadRequest {
    u64 id;
    u64 gpu_address;
    u64 size;
};

struct GpuReadResult {
    std::vector<u8> bytes;
    u64 address_space;
    std::string error;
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

[[nodiscard]] bool HasRequests() noexcept;

[[nodiscard]] std::future<AstcFusionResult> RequestAstcFusion(std::optional<bool> enable);
[[nodiscard]] std::optional<AstcFusionRequest> TakeAstcFusion();

void RequestCapture(CaptureRequest request);
void CancelCapture(u64 id);
[[nodiscard]] std::optional<CaptureResult> WaitCapture(u64 id, std::chrono::milliseconds timeout);
[[nodiscard]] std::optional<CaptureRequest> TakeCapture();
void FinishCapture(u64 id, CaptureResult result);

void RequestGpuRead(GpuReadRequest request);
void CancelGpuRead(u64 id);
[[nodiscard]] std::optional<GpuReadResult> WaitGpuRead(u64 id, std::chrono::milliseconds timeout);
[[nodiscard]] std::optional<GpuReadRequest> TakeGpuRead();
void FinishGpuRead(u64 id, GpuReadResult result);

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
