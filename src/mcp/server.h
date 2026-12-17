// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <memory>
#include <string>
#include <thread>

#include "common/common_types.h"
#include "mcp/control.h"
#include "mcp/protocol.h"
#include "mcp/timeline.h"
#include "mcp/activity.h"
#include "mcp/tool_registry.h"

namespace Core {
class System;
}

namespace httplib {
class Server;
}

namespace Mcp {

class Host;

struct ServerConfig {
    std::string bind_address = "127.0.0.1";
    u16 port = 6544;
    bool allow_writes = false;
    std::string bearer_token;
};

class Server {
public:
    Server(Core::System& system, Host& host, ServerConfig config);
    ~Server();

    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    std::string Start();
    void Stop();

    [[nodiscard]] bool IsRunning() const {
        return running.load();
    }
    [[nodiscard]] const ServerConfig& Config() const {
        return config;
    }
    [[nodiscard]] std::string Url() const;

    void SetWritesAllowed(bool allowed) {
        writes_allowed.store(allowed);
    }

    Timeline& GetTimeline() {
        return timeline;
    }
    ToolRegistry& Registry() {
        return registry;
    }
    ControlLease& Control() {
        return control;
    }

    static Timeline* ActiveTimeline();

    struct Summary {
        std::string url;
        size_t sessions = 0;
        std::string controller;
        bool writes = false;
        ActivityState activity;
    };
    [[nodiscard]] Summary GetSummary();

    ToolResult CallTool(const std::string& name, const json& arguments);

private:
    ToolContext MakeContext();

    Core::System& system;
    Host& host;
    ServerConfig config;
    std::atomic<bool> writes_allowed;

    Timeline& timeline;
    ControlLease control;
    ToolRegistry registry;
    std::unique_ptr<Protocol> protocol;

    std::unique_ptr<httplib::Server> http;
    std::thread http_thread;
    std::atomic<bool> running{false};
};

void RegisterAllTools(ToolRegistry& registry);

}
