// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: Copyright 2017 Citra Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include "common/announce_multiplayer_room.h"
#include "common/common_types.h"
#include "common/thread.h"

namespace Network {
class Room;
}

namespace Core {

class AnnounceMultiplayerSession {
public:
    using CallbackHandle = std::shared_ptr<std::function<void(const WebService::WebResult&)>>;

    AnnounceMultiplayerSession();
    ~AnnounceMultiplayerSession();

    CallbackHandle BindErrorCallback(std::function<void(const WebService::WebResult&)> function);

    void UnbindErrorCallback(CallbackHandle handle);

    WebService::WebResult Register();

    void Start();

    void Stop();

    AnnounceMultiplayerRoom::RoomList GetRoomList();

    [[nodiscard]] bool IsRunning() const {
        return announce_multiplayer_thread.has_value();
    }

    void UpdateCredentials();

private:
    void UpdateBackendData(std::shared_ptr<Network::Room> room);

    Common::Event shutdown_event;
    std::set<CallbackHandle> error_callbacks;
    std::optional<std::jthread> announce_multiplayer_thread;
    std::unique_ptr<AnnounceMultiplayerRoom::Backend> backend;
    std::mutex callback_mutex;
    std::atomic_bool registered = false;
};

}
