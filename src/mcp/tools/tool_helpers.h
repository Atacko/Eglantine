// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once


#include <algorithm>
#include <atomic>
#include <chrono>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include "mcp/timeline.h"
#include "mcp/tool.h"

namespace Settings {
class BasicSetting;
}

namespace Mcp {

struct ToolContext;

json PlayerSchema();
json InputStepsSchema();
size_t NpadIndex(const json& args);
std::string RunInputSteps(ToolContext& ctx, size_t npad, const json& steps);
json ControllerStateJson(ToolContext& ctx, size_t npad);

json EventJson(const Event& event);
json FilterProperties();
Timeline::Query ParseQuery(const json& args);
json PerfJson(ToolContext& ctx);

json GameScreenState(ToolContext& ctx, std::string& error);
std::string GameWaitScreen(ToolContext& ctx, const json& labels, std::chrono::milliseconds timeout,
                           json& state);
json GameProbes(ToolContext& ctx);
json RunRouteForTool(ToolContext& ctx, const std::string& name, std::stop_token stop,
                     std::string& error);
json RunPerfSample(ToolContext& ctx, const json& args);

json BaselineSave(ToolContext& ctx, const std::string& name, std::string& error);
json BaselineCheck(ToolContext& ctx, const std::string& name, double threshold, std::string& error,
                   std::vector<u8>* current_png);
void StopGameStateWork();
void StopMemoryWork();
std::optional<std::vector<u8>> RawCapturePng(ToolContext& ctx, u32 max_width, std::string& error);

void InstallTraceHooks();
void RemoveTraceHooks();

inline std::atomic<bool> g_server_stopping{false};
[[nodiscard]] inline bool ServerStopping() {
    return g_server_stopping.load(std::memory_order_relaxed);
}
inline bool SleepUnlessStopping(std::chrono::milliseconds duration,
                                std::stop_token stop = {}) {
    const auto until = std::chrono::steady_clock::now() + duration;
    while (std::chrono::steady_clock::now() < until) {
        if (ServerStopping() || stop.stop_requested()) {
            return false;
        }
        std::this_thread::sleep_for(
            std::min<std::chrono::milliseconds>(std::chrono::milliseconds{50},
                                                std::chrono::duration_cast<std::chrono::milliseconds>(
                                                    until - std::chrono::steady_clock::now()) +
                                                    std::chrono::milliseconds{1}));
    }
    return true;
}

u64 PresentedFrames();
u64 WaitFrames(u64 frames, std::chrono::milliseconds timeout, std::stop_token stop = {});

std::optional<u64> ResolveGuestAddress(ToolContext& ctx, const std::string& expr,
                                       std::string& error);

Settings::BasicSetting* FindAgentSetting(const std::string& name);
std::string SetSettingFromText(Settings::BasicSetting& setting, const std::string& value);

void StopAbTestWork();
void StopSessionAbTest(const std::string& session);
void StopSessionRoutes(const std::string& session);

json DebuggerStatusJson();
void StopDebuggerWork();
std::string AttachDebuggerAfterBoot(ToolContext& ctx);

}
