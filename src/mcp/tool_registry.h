// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>

#include "mcp/tool.h"

namespace Mcp {

class ToolRegistry {
public:
    void Add(Tool tool);

    [[nodiscard]] const Tool* Find(std::string_view name) const;
    [[nodiscard]] json ListJson() const;
    [[nodiscard]] size_t Size() const {
        return tools.size();
    }

    template <typename Fn>
    void ForEach(Fn&& fn) const {
        for (const auto& [name, tool] : tools) {
            fn(tool);
        }
    }

private:
    std::map<std::string, Tool, std::less<>> tools;
};

std::optional<std::string> ValidateArguments(const json& schema, const json& value,
                                             const std::string& path = "arguments");

bool IsValidToolName(std::string_view name);

void RegisterCoreTools(ToolRegistry& registry);
void RegisterEmulationTools(ToolRegistry& registry);
void RegisterInputTools(ToolRegistry& registry);
void RegisterDebugTools(ToolRegistry& registry);
void RegisterControlTools(ToolRegistry& registry);
void RegisterActTools(ToolRegistry& registry);
void RegisterTasTools(ToolRegistry& registry);
void RegisterPerfTools(ToolRegistry& registry);
void RegisterProcessTools(ToolRegistry& registry);
void RegisterMemoryTools(ToolRegistry& registry);
void RegisterTraceTools(ToolRegistry& registry);
void RegisterSettingsTools(ToolRegistry& registry);
void RegisterGameStateTools(ToolRegistry& registry);
void RegisterTimelineTools(ToolRegistry& registry);
void RegisterDebuggerTools(ToolRegistry& registry);
void RegisterArtifactTools(ToolRegistry& registry);
void RegisterAbTestTools(ToolRegistry& registry);

}
