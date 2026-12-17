// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "qt_common/discord/ipc/discord_ipc.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <string_view>
#include <utility>

#include <nlohmann/json.hpp>

#include "common/logging.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace DiscordRPC::Ipc {

namespace {

constexpr std::size_t MaxFrameSize = 16 * 1024;

#ifdef _WIN32
int ProcessId() {
    return static_cast<int>(GetCurrentProcessId());
}
#else
int ProcessId() {
    return static_cast<int>(::getpid());
}
#endif

std::string EventName(const nlohmann::json& message) {
    const auto event = message.find("evt");
    if (event != message.end() && event->is_string()) {
        return event->get<std::string>();
    }
    return {};
}

nlohmann::json ActivityToJson(const Activity& activity) {
    nlohmann::json assets;
    if (!activity.large_image.empty()) {
        assets["large_image"] = activity.large_image;
    }
    if (!activity.large_text.empty()) {
        assets["large_text"] = activity.large_text;
    }
    if (!activity.small_image.empty()) {
        assets["small_image"] = activity.small_image;
    }
    if (!activity.small_text.empty()) {
        assets["small_text"] = activity.small_text;
    }

    nlohmann::json result;
    if (!activity.state.empty()) {
        result["state"] = activity.state;
    }
    if (!activity.details.empty()) {
        result["details"] = activity.details;
    }
    if (activity.start_timestamp > 0) {
        result["timestamps"]["start"] = activity.start_timestamp;
    }
    if (!assets.empty()) {
        result["assets"] = std::move(assets);
    }
    if (!activity.buttons.empty()) {
        nlohmann::json buttons = nlohmann::json::array();
        for (const auto& button : activity.buttons) {
            if (button.label.empty() || button.url.empty() || buttons.size() >= 2) {
                continue;
            }
            buttons.push_back({{"label", button.label}, {"url", button.url}});
        }
        if (!buttons.empty()) {
            result["buttons"] = std::move(buttons);
        }
    }
    result["status_display_type"] = static_cast<int>(activity.status_display_type);
    return result;
}

}

Client::Client(std::string application_id_) : application_id{std::move(application_id_)} {
    worker = std::thread{[this] { Run(); }};
}

Client::~Client() {
    {
        std::lock_guard lock{mutex};
        quit = true;
    }
    cv.notify_all();
    if (worker.joinable()) {
        worker.join();
    }
    socket.Close();
}

void Client::SetActivity(const Activity& activity) {
    {
        std::lock_guard lock{mutex};
        desired = activity;
        active = true;
        pending = Pending::Set;
    }
    cv.notify_one();
}

void Client::ClearActivity() {
    {
        std::lock_guard lock{mutex};
        active = false;
        pending = Pending::Clear;
    }
    cv.notify_one();
}

void Client::Run() {
    using namespace std::chrono_literals;

    auto retry_delay = 500ms;
    while (true) {
        {
            std::lock_guard lock{mutex};
            if (quit) {
                break;
            }
        }

        if (!socket.IsOpen()) {
            if (!ConnectAndHandshake()) {
                std::unique_lock lock{mutex};
                cv.wait_for(lock, retry_delay, [this] { return quit; });
                retry_delay = std::min(retry_delay * 2, std::chrono::milliseconds{60000});
                continue;
            }
            retry_delay = 500ms;
            last_ping = std::chrono::steady_clock::now();
            last_received = last_ping;
        }

        if (!FlushPending() || !Pump()) {
            socket.Close();
            continue;
        }

        const auto now = std::chrono::steady_clock::now();
        if (now - last_received > 60s) {
            LOG_DEBUG(Frontend, "Discord RPC connection went stale, reconnecting");
            socket.Close();
            continue;
        }
        if (now - last_ping >= 15s) {
            const nlohmann::json heartbeat{std::to_string(++nonce)};
            if (!SendFrame(Opcode::Ping, heartbeat.dump())) {
                socket.Close();
                continue;
            }
            last_ping = now;
        }

        WaitForWork(250ms);
    }

    socket.Close();
}

bool Client::ConnectAndHandshake() {
    using namespace std::chrono_literals;

    for (const auto& path : GetSocketPaths()) {
        {
            std::lock_guard lock{mutex};
            if (quit) {
                return false;
            }
        }

        if (!socket.Open(path)) {
            continue;
        }

        const nlohmann::json handshake{{"v", 1}, {"client_id", application_id}};
        if (!SendFrame(Opcode::Handshake, handshake.dump())) {
            socket.Close();
            continue;
        }

        const auto deadline = std::chrono::steady_clock::now() + 2s;
        auto ready = false;
        while (std::chrono::steady_clock::now() < deadline) {
            {
                std::lock_guard lock{mutex};
                if (quit) {
                    socket.Close();
                    return false;
                }
            }

            Opcode opcode{};
            std::string body;
            const auto remaining = std::max(
                std::chrono::milliseconds{0},
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    deadline - std::chrono::steady_clock::now()));
            const auto result = ReadFrame(remaining, &opcode, &body);
            if (result != ReadResult::Ok) {
                break;
            }
            last_received = std::chrono::steady_clock::now();

            if (opcode == Opcode::Ping) {
                SendFrame(Opcode::Pong, body);
                continue;
            }
            if (opcode != Opcode::Frame) {
                break;
            }

            const auto message = nlohmann::json::parse(body, nullptr, false);
            if (message.is_discarded()) {
                break;
            }

            const auto event = EventName(message);
            if (event == "READY") {
                ready = true;
                break;
            }
            if (event == "ERROR") {
                LOG_DEBUG(Frontend, "Discord RPC handshake rejected: {}", body);
                break;
            }
        }

        if (ready) {
            std::lock_guard lock{mutex};
            sync_required = true;
            LOG_INFO(Frontend, "Discord RPC connected through {}", path);
            return true;
        }
        socket.Close();
    }

    return false;
}

bool Client::FlushPending() {
    Pending action{Pending::None};
    Activity value;
    {
        std::lock_guard lock{mutex};
        if (pending != Pending::None) {
            action = pending;
            pending = Pending::None;
        } else if (sync_required && active) {
            action = Pending::Set;
        }
        sync_required = false;
        value = desired;
    }

    if (action == Pending::None) {
        return true;
    }

    nlohmann::json args{{"pid", ProcessId()}};
    if (action == Pending::Set) {
        args["activity"] = ActivityToJson(value);
    } else {
        args["activity"] = nullptr;
    }

    const nlohmann::json command{
        {"cmd", "SET_ACTIVITY"}, {"args", std::move(args)}, {"nonce", std::to_string(++nonce)}};
    if (SendFrame(Opcode::Frame, command.dump())) {
        return true;
    }

    std::lock_guard lock{mutex};
    if (pending == Pending::None) {
        pending = action;
        desired = value;
    }
    return false;
}

bool Client::Pump() {
    for (;;) {
        Opcode opcode{};
        std::string body;
        const auto result = ReadFrame(std::chrono::milliseconds{0}, &opcode, &body);
        if (result == ReadResult::Timeout) {
            return true;
        }
        if (result != ReadResult::Ok) {
            return false;
        }

        last_received = std::chrono::steady_clock::now();
        if (opcode == Opcode::Ping) {
            if (!SendFrame(Opcode::Pong, body)) {
                return false;
            }
        } else if (opcode == Opcode::Close) {
            return false;
        } else if (opcode == Opcode::Frame && !body.empty()) {
            const auto message = nlohmann::json::parse(body, nullptr, false);
            if (!message.is_discarded() && EventName(message) == "ERROR") {
                LOG_DEBUG(Frontend, "Discord RPC rejected an update: {}", body);
            }
        }
    }
}

bool Client::SendFrame(Opcode opcode, const std::string& body) {
    if (body.size() > MaxFrameSize) {
        return false;
    }

    std::array<char, 8> header{};
    const auto opcode_value = static_cast<std::uint32_t>(opcode);
    const auto length_value = static_cast<std::uint32_t>(body.size());
    std::memcpy(header.data(), &opcode_value, sizeof(opcode_value));
    std::memcpy(header.data() + sizeof(opcode_value), &length_value, sizeof(length_value));

    return socket.Write(std::string_view{header.data(), header.size()}) && socket.Write(body);
}

Client::ReadResult Client::ReadFrame(std::chrono::milliseconds first_byte_timeout, Opcode* opcode,
                                     std::string* body) {
    if (!socket.WaitReadable(first_byte_timeout)) {
        return ReadResult::Timeout;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    std::array<std::uint32_t, 2> header{};
    auto result = ReadExact(header.data(), sizeof(header), deadline);
    if (result != ReadResult::Ok) {
        return result;
    }

    const auto length = header[1];
    if (length > MaxFrameSize) {
        return ReadResult::Error;
    }

    body->assign(length, '\0');
    if (length > 0) {
        result = ReadExact(body->data(), length, deadline);
        if (result != ReadResult::Ok) {
            return result;
        }
    }

    *opcode = static_cast<Opcode>(header[0]);
    return ReadResult::Ok;
}

Client::ReadResult Client::ReadExact(void* data, std::size_t size, TimePoint deadline) {
    auto* output = static_cast<char*>(data);
    std::size_t received = 0;
    while (received < size) {
        const auto result = socket.Read(output + received, size - received);
        if (result > 0) {
            received += static_cast<std::size_t>(result);
            continue;
        }
        if (result == 0) {
            return ReadResult::Closed;
        }
        if (result != -2) {
            return ReadResult::Error;
        }

        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            return ReadResult::Timeout;
        }
        const auto remaining =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
        if (!socket.WaitReadable(remaining)) {
            return ReadResult::Timeout;
        }
    }
    return ReadResult::Ok;
}

void Client::WaitForWork(std::chrono::milliseconds timeout) {
    std::unique_lock lock{mutex};
    cv.wait_for(lock, timeout, [this] { return quit || pending != Pending::None; });
}

}
