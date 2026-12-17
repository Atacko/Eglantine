// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <chrono>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace DiscordRPC::Ipc {

[[nodiscard]] std::vector<std::string> GetSocketPaths();

class Socket {
public:
    Socket() = default;
    ~Socket();

    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    Socket(Socket&&) = delete;
    Socket& operator=(Socket&&) = delete;

    bool Open(const std::string& path);
    void Close();
    [[nodiscard]] bool IsOpen() const;

    bool Write(std::string_view data);

    [[nodiscard]] std::ptrdiff_t Read(void* data, std::size_t size);

    [[nodiscard]] bool WaitReadable(std::chrono::milliseconds timeout);

private:
#ifdef _WIN32
    void* handle{nullptr};
#else
    int fd{-1};
#endif
};

}
