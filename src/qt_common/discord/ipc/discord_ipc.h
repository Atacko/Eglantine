// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "qt_common/discord/ipc/discord_socket.h"

namespace DiscordRPC::Ipc {

enum class StatusDisplayType : int {
    Name = 0,
    State = 1,
    Details = 2,
};

struct Button {
    std::string label;
    std::string url;
};

struct Activity {
    std::string state;
    std::string details;
    std::string large_image;
    std::string large_text;
    std::string small_image;
    std::string small_text;
    std::int64_t start_timestamp{};
    StatusDisplayType status_display_type{StatusDisplayType::Name};
    std::vector<Button> buttons;
};

class Client {
public:
    explicit Client(std::string application_id);
    ~Client();

    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    void SetActivity(const Activity& activity);
    void ClearActivity();

private:
    enum class Opcode : std::uint32_t {
        Handshake = 0,
        Frame = 1,
        Close = 2,
        Ping = 3,
        Pong = 4,
    };

    enum class ReadResult {
        Ok,
        Timeout,
        Closed,
        Error,
    };

    enum class Pending {
        None,
        Set,
        Clear,
    };

    using TimePoint = std::chrono::steady_clock::time_point;

    void Run();
    bool ConnectAndHandshake();
    bool FlushPending();
    bool Pump();
    bool SendFrame(Opcode opcode, const std::string& body);
    ReadResult ReadFrame(std::chrono::milliseconds first_byte_timeout, Opcode* opcode,
                         std::string* body);
    ReadResult ReadExact(void* data, std::size_t size, TimePoint deadline);
    void WaitForWork(std::chrono::milliseconds timeout);

    std::string application_id;
    Socket socket;
    std::thread worker;

    std::mutex mutex;
    std::condition_variable cv;
    bool quit{false};
    bool active{false};
    bool sync_required{false};
    Pending pending{Pending::None};
    Activity desired;

    std::uint64_t nonce{0};
    TimePoint last_ping{};
    TimePoint last_received{};
};

}
