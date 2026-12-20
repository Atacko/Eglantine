// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <chrono>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

#include "mcp/context.h"
#include "mcp/tool.h"

namespace Mcp {

class ToolRegistry;

inline constexpr const char* kSupportedProtocolVersions[] = {"2025-11-25", "2025-06-18",
                                                              "2025-03-26"};

struct HttpRequest {
    std::string method;
    std::string path;
    std::map<std::string, std::string> headers;
    std::string body;

    [[nodiscard]] std::optional<std::string> Header(const std::string& lowercase_name) const;
};

struct HttpResponse {
    int status = 200;
    std::string content_type;
    std::string body;
    std::vector<std::pair<std::string, std::string>> headers;
};

struct Resource {
    std::string uri;
    std::string name;
    std::string description;
    std::string mime_type = "application/json";
    std::function<std::string(ToolContext&)> read;
};

struct Prompt {
    std::string name;
    std::string description;
    json arguments = json::array();
    std::function<std::string(const json& arguments)> render;
};

struct ProtocolOptions {
    std::string server_version = "dev";
    std::string instructions;
    std::vector<Resource> resources;
    std::vector<Prompt> prompts;
    std::string bearer_token;
    size_t max_body_bytes = 1 << 20;
    size_t max_sessions = 16;
    std::function<void(const std::string& session_id)> on_session_end;
};

class Protocol {
public:
    using ContextFactory = std::function<ToolContext()>;

    Protocol(const ToolRegistry& registry, ProtocolOptions options, ContextFactory context_factory);

    HttpResponse Handle(const HttpRequest& request);

    [[nodiscard]] size_t SessionCount() const;

    [[nodiscard]] bool HasSession(const std::string& id) const;

    [[nodiscard]] static bool IsAllowedOrigin(const std::string& origin);
    [[nodiscard]] static bool IsAllowedHost(const std::string& host);

private:
    struct Session {
        std::string protocol_version;
        std::chrono::steady_clock::time_point last_used;
        std::stop_source stop;
    };

    HttpResponse HandlePost(const HttpRequest& request);
    std::optional<json> Dispatch(const json& message, const HttpRequest& request,
                                 std::string& new_session_id, int& http_status);
    json HandleInitialize(const json& params, std::string& new_session_id);
    json HandleToolsCall(const json& id, const json& params, const std::string& session_id);

    std::string CreateSession(std::string protocol_version);
    void ReleaseLease(const std::string& session_id);

    const ToolRegistry& registry;
    ProtocolOptions options;
    ContextFactory context_factory;

    mutable std::mutex sessions_mutex;
    std::map<std::string, Session> sessions;

    std::mutex mutating_tools_mutex;
};

json JsonRpcError(const json& id, int code, std::string message);

}
