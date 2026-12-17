// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <functional>
#include <optional>
#include <span>
#include <string>

#include <nlohmann/json.hpp>

#include "common/common_types.h"

namespace Mcp {

using json = nlohmann::json;

struct ToolContext;

struct ToolAnnotations {
    bool read_only = false;
    bool destructive = false;
    bool idempotent = false;
    bool open_world = false;
};

struct ToolResult {
    json content = json::array();
    std::optional<json> structured;
    bool is_error = false;

    static ToolResult Text(std::string text);
    static ToolResult Error(std::string text);
    static ToolResult Structured(json value);

    ToolResult& AddText(std::string text);
    ToolResult& AddImage(std::span<const u8> bytes, std::string mime_type);

    [[nodiscard]] json ToJson() const;
};

using ToolHandler = std::function<ToolResult(ToolContext& context, const json& arguments)>;

struct Tool {
    std::string name;
    std::string title;
    std::string description;
    json input_schema = json{{"type", "object"}, {"properties", json::object()}};
    std::optional<json> output_schema;
    ToolAnnotations annotations;
    bool requires_game = false;
    bool requires_write = false;
    bool requires_control = false;
    ToolHandler handler;

    [[nodiscard]] json DefinitionJson() const;
};

std::string Base64Encode(std::span<const u8> bytes);

}
