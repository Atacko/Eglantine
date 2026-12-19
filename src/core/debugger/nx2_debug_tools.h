// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json_fwd.hpp>

#include "common/common_types.h"
#include "hid_core/frontend/emulated_controller.h"

namespace Core {
class System;
}

namespace Core::Memory {
class Memory;
}

namespace Core::Nx2Debug {

class Server;
struct Endpoint;
struct ToolState;

class Service {
public:
    explicit Service(System& system, std::string title, u64 program_id, const Endpoint& endpoint,
                     std::filesystem::path dump_directory);
    ~Service();

    Service(const Service&) = delete;
    Service& operator=(const Service&) = delete;

private:
    std::shared_ptr<ToolState> state;
    std::unique_ptr<Server> server;
};

[[nodiscard]] u64 ParseShaderHash(std::string_view text);

[[nodiscard]] u64 ParseDrawHash(std::string_view text);

[[nodiscard]] nlohmann::json NvnStatsFromLog(std::span<const std::string> lines,
                                             size_t census_lines);

[[nodiscard]] nlohmann::json ApplyNvnDrawSkip(const nlohmann::json& params);

enum class AstcFusionOutcome { NotVulkan, VtxHle, Queued, Done };

struct AstcFusionState {
    bool supported{};
    bool enabled{};
    size_t marked_for_refresh{};
};

[[nodiscard]] nlohmann::json AstcFusionReply(AstcFusionOutcome outcome, std::optional<bool> enable,
                                             std::optional<AstcFusionState> state);

[[nodiscard]] std::vector<u8> ParseHexBytes(std::string_view text);

struct CaptureOptions {
    bool sampled{};
    bool buffers{};
    u64 sampled_max_mib{};
    bool sampled_tics{};
};

[[nodiscard]] nlohmann::json CaptureFrameResult(const std::filesystem::path& directory,
                                                bool vtx_hle, const CaptureOptions& options,
                                                size_t manifest_lines);

[[nodiscard]] nlohmann::json FormatMemory(std::span<const u8> bytes, std::string_view as);

[[nodiscard]] std::optional<u64> ReadGuestMemory(Memory::Memory& memory, u64 address,
                                                 std::span<u8> out);

struct GuestSearch {
    std::vector<u64> hits;
    u64 next;
    bool complete;
    u64 scanned;
};

[[nodiscard]] GuestSearch SearchGuestMemory(Memory::Memory& memory, std::span<const u8> pattern,
                                            u64 start, u64 end, size_t max_hits,
                                            std::chrono::steady_clock::time_point deadline);

struct InputStep {
    HID::InjectedInput input;
    u64 frames;
};

[[nodiscard]] InputStep ParseInputStep(const nlohmann::json& step);

[[nodiscard]] std::optional<HID::InjectedInput> InputAt(std::span<const InputStep> steps, u64 start,
                                                        u64 now);

[[nodiscard]] std::unique_ptr<Service> MaybeStartService(System& system, std::string title,
                                                         u64 program_id);

}
