// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "common/polyfill_thread.h"
#include "common/thread.h"
#include "core/hle/result.h"
#include "core/hle/service/hle_ipc.h"
#include "core/hle/service/os/multi_wait.h"
#include "core/hle/service/os/mutex.h"

namespace Core {
class System;
}

namespace Kernel {
class KEvent;
class KProcess;
class KServerPort;
class KServerSession;
}

namespace Service {

class Port;
class Session;

class ServerManager {
public:
    using DeferralCancelHandler = std::function<void(const HLERequestContext&)>;

    explicit ServerManager(Core::System& system);
    ~ServerManager();

    Result RegisterSession(Kernel::KServerSession* session,
                           std::shared_ptr<SessionRequestManager> manager);
    Result RegisterNamedService(const std::string& service_name,
                                SessionRequestHandlerFactory&& handler_factory,
                                u32 max_sessions = 64);
    Result RegisterNamedService(const std::string& service_name,
                                std::shared_ptr<SessionRequestHandler>&& handler,
                                u32 max_sessions = 64);
    Result ManageNamedPort(const std::string& service_name,
                           SessionRequestHandlerFactory&& handler_factory, u32 max_sessions = 64);
    Result ManageDeferral(Kernel::KEvent** out_event);
    void SetDeferralCancelHandler(DeferralCancelHandler&& handler);

    Result LoopProcess();
    bool HasGuestWorkers();
    void RequestStop();
    void StartAdditionalHostThreads(const char* name, size_t num_threads);

    [[nodiscard]] std::shared_ptr<SessionRequestManager> FindSessionManager(
        const Kernel::KServerSession* server_session) const;
    [[nodiscard]] bool HasPort(const Kernel::KServerPort* server_port) const;
    bool TryAcceptSessionForPort(const Kernel::KServerPort* server_port);

    static void RunServer(std::unique_ptr<ServerManager>&& server);
    static u64 LoopsStarted();
    static void SetThreadStartSignal(std::shared_ptr<Common::Event> signal);

private:
    void LinkToDeferredList(MultiWaitHolder* holder);
    void LinkDeferred();
    MultiWaitHolder* WaitSignaled();
    Result Process(MultiWaitHolder* holder);
    bool WaitAndProcessImpl();
    Result LoopProcessImpl();

    Result OnPortEvent(Port* port);
    Result OnSessionEvent(Session* session);
    Result OnDeferralEvent();
    Result CompleteSyncRequest(Session* session);
    void RetireDeferredRequest(Session* session);

private:
    void DestroySession(Session* session);

private:
    Core::System& m_system;
    Mutex m_selection_mutex;

    Kernel::KEvent* m_wakeup_event{};
    Kernel::KEvent* m_deferral_event{};
    DeferralCancelHandler m_deferral_cancel_handler{};

    mutable std::mutex m_deferred_list_mutex{};
    MultiWait m_deferred_list{};

    MultiWait m_multi_wait{};
    Common::IntrusiveListBaseTraits<Port>::ListType m_servers{};
    Common::IntrusiveListBaseTraits<Session>::ListType m_sessions{};
    std::list<Session*> m_deferred_sessions{};
    u64 m_deferral_epoch{};
    std::optional<MultiWaitHolder> m_wakeup_holder{};
    std::optional<MultiWaitHolder> m_deferral_holder{};

    Common::Event m_stopped{};
    std::vector<std::jthread> m_threads{};
    Kernel::KProcess* m_host_process{};
    bool m_host_process_known{};
    std::stop_source m_stop_source{};
    std::atomic<bool> m_loop_started{false};
    bool m_host_served{};
    size_t m_guest_workers{};
};

}
