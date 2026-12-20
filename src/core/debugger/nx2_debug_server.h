// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

#include "common/common_types.h"

namespace Core::Nx2Debug {

struct Endpoint {
    std::string host;
    u16 port;
};

[[nodiscard]] std::optional<Endpoint> ParseEndpoint(std::string_view text, std::string& error);

using ClientGone = std::function<bool()>;

using Handler =
    std::function<nlohmann::json(const nlohmann::json& params, const ClientGone& client_gone)>;
using Handlers = std::map<std::string, Handler, std::less<>>;

[[nodiscard]] std::string HandleRequest(
    const Handlers& handlers, std::string_view line,
    const ClientGone& client_gone = [] { return false; });

[[nodiscard]] std::string Base64(std::span<const u8> data);

class Server {
public:
    explicit Server(const Endpoint& endpoint, Handlers handlers);
    ~Server();

    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    [[nodiscard]] u16 Port() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

}
