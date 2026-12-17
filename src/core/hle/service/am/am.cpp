// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <optional>

#include "core/hle/service/am/am.h"
#include "core/hle/service/am/button_poller.h"
#include "core/hle/service/am/event_observer.h"
#include "core/hle/service/am/service/all_system_applet_proxies_service.h"
#include "core/hle/service/am/service/application_proxy_service.h"
#include "core/hle/service/am/window_system.h"
#include "core/hle/service/server_manager.h"
#include "core/savestate/enabled.h"

namespace Service::AM {

void LoopProcess(Core::System& system) {
    WindowSystem window_system(system);
    // With save states on, the poller and observer are made after the services (the order the
    // save-state service inventory was built with); off, before them as upstream does.
    const bool save_states = Core::SaveState::Enabled();
    std::optional<ButtonPoller> button_poller;
    std::optional<EventObserver> event_observer;
    if (!save_states) {
        button_poller.emplace(system, window_system);
        event_observer.emplace(system, window_system);
    }
    auto server_manager = std::make_unique<ServerManager>(system);

    server_manager->RegisterNamedService(
        "appletAE", std::make_shared<IAllSystemAppletProxiesService>(system, window_system));
    server_manager->RegisterNamedService(
        "appletOE", std::make_shared<IApplicationProxyService>(system, window_system));

    if (save_states) {
        button_poller.emplace(system, window_system);
        event_observer.emplace(system, window_system);
    }
    ServerManager::RunServer(std::move(server_manager));
}

} // namespace Service::AM
