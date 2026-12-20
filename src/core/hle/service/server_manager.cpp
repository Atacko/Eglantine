// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <atomic>
#include <utility>

#include "common/scope_exit.h"

#include "core/core.h"
#include "core/det_mode.h"
#include "core/hle/kernel/k_client_port.h"
#include "core/hle/kernel/k_client_session.h"
#include "core/hle/kernel/k_event.h"
#include "core/hle/kernel/k_object_name.h"
#include "core/hle/kernel/k_port.h"
#include "core/hle/kernel/k_server_port.h"
#include "core/hle/kernel/k_server_session.h"
#include "core/hle/kernel/k_session.h"
#include "core/hle/kernel/k_synchronization_object.h"
#include "core/hle/kernel/k_thread.h"
#include "core/hle/kernel/svc_results.h"
#include "core/hle/service/hle_ipc.h"
#include "core/hle/service/ipc_helpers.h"
#include "core/savestate/enabled.h"
#include "core/hle/service/server_manager.h"
#include "core/hle/service/sm/sm.h"

namespace Service {

enum class UserDataTag {
    Port,
    Session,
    DeferEvent,
};

class Port : public MultiWaitHolder, public Common::IntrusiveListBaseNode<Port> {
public:
    explicit Port(Kernel::KernelCore& kernel, Kernel::KServerPort* server_port,
                  SessionRequestHandlerFactory&& handler_factory, CreationKind creation_kind,
                  std::string service_name)
        : MultiWaitHolder(server_port), m_handler_factory(std::move(handler_factory)),
          m_kernel{kernel}, m_creation_kind{creation_kind},
          m_service_name{std::move(service_name)} {
        this->SetUserData(static_cast<uintptr_t>(UserDataTag::Port));
    }

    ~Port() {
        this->GetNativeHandle()->Close(m_kernel);
    }

    SessionRequestHandlerPtr CreateHandler() {
        return m_handler_factory();
    }

    CreationKind GetCreationKind() const {
        return m_creation_kind;
    }

    const std::string& GetServiceName() const {
        return m_service_name;
    }

private:
    const SessionRequestHandlerFactory m_handler_factory;
    Kernel::KernelCore& m_kernel;
    CreationKind m_creation_kind;
    std::string m_service_name;
};

class Session : public MultiWaitHolder, public Common::IntrusiveListBaseNode<Session> {
public:
    explicit Session(Kernel::KernelCore& kernel, Kernel::KServerSession* server_session, std::shared_ptr<SessionRequestManager>&& manager)
        : MultiWaitHolder(server_session), m_manager(std::move(manager))
        , m_kernel{kernel}
    {
        this->SetUserData(static_cast<uintptr_t>(UserDataTag::Session));
    }

    ~Session() {
        this->GetNativeHandle()->Close(m_kernel);
    }

    std::shared_ptr<SessionRequestManager>& GetManager() {
        return m_manager;
    }

    const std::shared_ptr<SessionRequestManager>& GetManager() const {
        return m_manager;
    }

    std::shared_ptr<HLERequestContext>& GetContext() {
        return m_context;
    }

private:
    std::shared_ptr<SessionRequestManager> m_manager;
    std::shared_ptr<HLERequestContext> m_context;
    Kernel::KernelCore& m_kernel;
};

ServerManager::ServerManager(Core::System& system)
    : m_system{system}
    , m_selection_mutex{system}
    , m_host_served{Core::Det::g_mode_requested &&
                    Kernel::GetCurrentThread(system.Kernel()).IsDummyThread()}
{
    m_host_process = Kernel::GetCurrentProcessPointer(system.Kernel());
    m_host_process_known = Core::SaveState::Enabled();

    m_wakeup_event = Kernel::KEvent::Create(system.Kernel());
    m_wakeup_event->Initialize(m_system.Kernel(), nullptr);

    Kernel::KEvent::Register(system.Kernel(), m_wakeup_event);

    m_wakeup_holder.emplace(std::addressof(m_wakeup_event->GetReadableEvent()));
    m_wakeup_holder->LinkToMultiWait(std::addressof(m_deferred_list));

    m_system.Kernel().RegisterServerManager(this);
}

ServerManager::~ServerManager() {
    m_system.Kernel().UnregisterServerManager(this);

    m_stop_source.request_stop();
    m_wakeup_event->Signal(m_system.Kernel());

    m_stopped.Wait();

    auto port_it = m_servers.begin();
    while (port_it != m_servers.end()) {
        auto* const port = std::addressof(*port_it);
        port_it = m_servers.erase(port_it);
        delete port;
    }

    auto session_it = m_sessions.begin();
    while (session_it != m_sessions.end()) {
        auto* const session = std::addressof(*session_it);
        session_it = m_sessions.erase(session_it);
        delete session;
    }

    m_wakeup_event->GetReadableEvent().Close(m_system.Kernel());
    m_wakeup_event->Close(m_system.Kernel());

    if (m_deferral_event) {
        m_deferral_event->GetReadableEvent().Close(m_system.Kernel());
    }
}

void ServerManager::RunServer(std::unique_ptr<ServerManager>&& server_manager) {
    server_manager->m_system.RunServer(std::move(server_manager));
}

Result ServerManager::RegisterSession(Kernel::KServerSession* server_session,
                                      std::shared_ptr<SessionRequestManager> manager) {
    auto* session = new Session(m_system.Kernel(), server_session, std::move(manager));

    {
        std::scoped_lock ll{m_deferred_list_mutex};
        m_sessions.push_back(*session);
        if (m_host_served) {
            server_session->SetHostServed();
        }
    }

    this->LinkToDeferredList(session);

    R_SUCCEED();
}

Result ServerManager::RegisterNamedService(const std::string& service_name,
                                           SessionRequestHandlerFactory&& handler_factory,
                                           u32 max_sessions) {
    Kernel::KServerPort* server_port{};
    R_ASSERT(m_system.ServiceManager().RegisterService(std::addressof(server_port), service_name,
                                                       max_sessions, handler_factory));

    auto* server = new Port(m_system.Kernel(), server_port, std::move(handler_factory),
                            CreationKind::SmService, service_name);

    {
        std::scoped_lock ll{m_deferred_list_mutex};
        m_servers.push_back(*server);
        if (m_host_served) {
            static_cast<Kernel::KServerPort*>(server->GetNativeHandle())->SetHostServed();
        }
    }

    this->LinkToDeferredList(server);

    R_SUCCEED();
}

Result ServerManager::RegisterNamedService(const std::string& service_name,
                                           std::shared_ptr<SessionRequestHandler>&& handler,
                                           u32 max_sessions) {
    const auto HandlerFactory = [handler]() { return handler; };

    R_RETURN(this->RegisterNamedService(service_name, std::move(HandlerFactory), max_sessions));
}

Result ServerManager::ManageNamedPort(const std::string& service_name,
                                      SessionRequestHandlerFactory&& handler_factory,
                                      u32 max_sessions) {
    auto* port = Kernel::KPort::Create(m_system.Kernel());
    port->Initialize(m_system.Kernel(), max_sessions, false, 0);

    Kernel::KPort::Register(m_system.Kernel(), port);

    SCOPE_EXIT {
        port->GetClientPort().Close(m_system.Kernel());
        port->GetServerPort().Close(m_system.Kernel());
    };

    R_TRY(Kernel::KObjectName::NewFromName(m_system.Kernel(), std::addressof(port->GetClientPort()),
                                           service_name.c_str()));

    port->GetServerPort().Open(m_system.Kernel());

    auto* server = new Port(m_system.Kernel(), std::addressof(port->GetServerPort()),
                            std::move(handler_factory), CreationKind::NamedPort, service_name);

    {
        std::scoped_lock ll{m_deferred_list_mutex};
        m_servers.push_back(*server);
        if (m_host_served) {
            static_cast<Kernel::KServerPort*>(server->GetNativeHandle())->SetHostServed();
        }
    }

    this->LinkToDeferredList(server);

    R_SUCCEED();
}

Result ServerManager::ManageDeferral(Kernel::KEvent** out_event) {
    m_deferral_event = Kernel::KEvent::Create(m_system.Kernel());
    ASSERT(m_deferral_event != nullptr);

    m_deferral_event->Initialize(m_system.Kernel(), nullptr);

    Kernel::KEvent::Register(m_system.Kernel(), m_deferral_event);

    *out_event = m_deferral_event;

    m_deferral_holder.emplace(std::addressof(m_deferral_event->GetReadableEvent()));
    m_deferral_holder->SetUserData(static_cast<uintptr_t>(UserDataTag::DeferEvent));
    this->LinkToDeferredList(std::addressof(*m_deferral_holder));

    R_SUCCEED();
}

void ServerManager::SetDeferralCancelHandler(DeferralCancelHandler&& handler) {
    ASSERT(m_threads.empty());
    m_deferral_cancel_handler = std::move(handler);
}

void ServerManager::StartAdditionalHostThreads(const char* name, size_t num_threads) {
    std::scoped_lock lock{m_deferred_list_mutex};
    if (m_stop_source.stop_requested()) {
        return;
    }
    if (Core::Det::ModeActive() && !m_host_served) {
        for (; m_guest_workers < num_threads; ++m_guest_workers) {
            m_system.Kernel().RunOnGuestCoreThread([this] { this->LoopProcessImpl(); });
        }
        return;
    }
    if (Core::Det::g_mode_requested && !m_host_served) {
        m_host_served = true;
        for (auto& session : m_sessions) {
            static_cast<Kernel::KServerSession*>(session.GetNativeHandle())->SetHostServed();
        }
        for (auto& server : m_servers) {
            static_cast<Kernel::KServerPort*>(server.GetNativeHandle())->SetHostServed();
        }
    }
    for (size_t i = m_threads.size(); i < num_threads; ++i) {
        auto thread_name = fmt::format("{}:{}", name, i + 1);
        auto& kernel = m_system.Kernel();
        LOG_DEBUG(Service, "server worker {}: host process known {}, {} (current {}, application {})",
                 thread_name, m_host_process_known, fmt::ptr(m_host_process),
                 fmt::ptr(Kernel::GetCurrentProcessPointer(kernel)),
                 fmt::ptr(kernel.ApplicationProcess()));
        m_threads.emplace_back(
            m_host_process_known
                ? kernel.RunOnHostCoreThread(std::move(thread_name),
                                             [&] { this->LoopProcessImpl(); }, m_host_process)
                : kernel.RunOnHostCoreThread(std::move(thread_name),
                                             [&] { this->LoopProcessImpl(); }));
    }
}

bool ServerManager::HasGuestWorkers() {
    std::scoped_lock lock{m_deferred_list_mutex};
    return m_guest_workers != 0;
}

void ServerManager::RequestStop() {
    m_stop_source.request_stop();
    m_wakeup_event->Signal(m_system.Kernel());
}

namespace {
std::atomic<u64> g_loops_started{};
thread_local std::shared_ptr<Common::Event> t_start_signal;
}

u64 ServerManager::LoopsStarted() {
    return g_loops_started.load(std::memory_order_acquire);
}

void ServerManager::SetThreadStartSignal(std::shared_ptr<Common::Event> signal) {
    t_start_signal = std::move(signal);
}

Result ServerManager::LoopProcess() {
    g_loops_started.fetch_add(1, std::memory_order_release);
    if (auto signal = std::exchange(t_start_signal, nullptr)) {
        signal->Set();
    }
    SCOPE_EXIT {
        std::vector<std::jthread> workers;
        {
            std::scoped_lock lock{m_deferred_list_mutex};
            workers.swap(m_threads);
        }
        workers.clear();
        m_stopped.Set();
    };

    R_RETURN(this->LoopProcessImpl());
}

void ServerManager::LinkToDeferredList(MultiWaitHolder* holder) {
    {
        std::scoped_lock lk{m_deferred_list_mutex};
        holder->LinkToMultiWait(std::addressof(m_deferred_list));
    }

    m_wakeup_event->Signal(m_system.Kernel());
}

void ServerManager::LinkDeferred() {
    std::scoped_lock lk{m_deferred_list_mutex};
    m_multi_wait.MoveAll(std::addressof(m_deferred_list));
}

MultiWaitHolder* ServerManager::WaitSignaled() {
    std::scoped_lock lk{m_selection_mutex};

    while (true) {
        this->LinkDeferred();

        if (m_stop_source.stop_requested()) {
            return nullptr;
        }

        auto* selected = m_multi_wait.WaitAny(m_system.Kernel());
        if (selected == nullptr) {
            continue;
        }
        if (selected == std::addressof(*m_wakeup_holder)) {
            m_wakeup_event->Clear(m_system.Kernel());
        } else {
            selected->UnlinkFromMultiWait();
            return selected;
        }
    }
}

Result ServerManager::Process(MultiWaitHolder* holder) {
    switch (static_cast<UserDataTag>(holder->GetUserData())) {
    case UserDataTag::Session:
        R_RETURN(this->OnSessionEvent(static_cast<Session*>(holder)));
    case UserDataTag::Port:
        R_RETURN(this->OnPortEvent(static_cast<Port*>(holder)));
    case UserDataTag::DeferEvent:
        R_RETURN(this->OnDeferralEvent());
    default:
        UNREACHABLE();
    }
}

bool ServerManager::WaitAndProcessImpl() {
    if (auto* signaled_holder = this->WaitSignaled(); signaled_holder != nullptr) {
        R_ASSERT(this->Process(signaled_holder));
        return true;
    } else {
        return false;
    }
}

Result ServerManager::LoopProcessImpl() {
    m_loop_started.store(true, std::memory_order_release);
    while (!m_stop_source.stop_requested()) {
        this->WaitAndProcessImpl();
    }

    R_SUCCEED();
}

Result ServerManager::OnPortEvent(Port* server) {
    auto* server_port = static_cast<Kernel::KServerPort*>(server->GetNativeHandle());
    Kernel::KServerSession* server_session = server_port->AcceptSession(m_system.Kernel());
    if (server_session == nullptr) {
        this->LinkToDeferredList(server);
        R_SUCCEED();
    }

    auto manager = std::make_shared<SessionRequestManager>(m_system.Kernel(), *this);
    manager->SetSessionHandler(server->CreateHandler());
    if (Core::SaveState::Enabled()) {
        manager->SetRootCreationNode(
            MakeCreationNode(server->GetCreationKind(), server->GetServiceName()));
    }

    this->RegisterSession(server_session, std::move(manager));

    this->LinkToDeferredList(server);

    R_SUCCEED();
}

Result ServerManager::OnSessionEvent(Session* session) {
    Result res = ResultSuccess;

    auto* server_session = static_cast<Kernel::KServerSession*>(session->GetNativeHandle());
    res = server_session->ReceiveRequestHLE(m_system.Kernel(), &session->GetContext(), session->GetManager());

    if (res == Kernel::ResultSessionClosed) {
        this->DestroySession(session);
        R_SUCCEED();
    }

    R_ASSERT(res);

    R_RETURN(this->CompleteSyncRequest(session));
}

Result ServerManager::CompleteSyncRequest(Session* session) {
    Result res = ResultSuccess;
    Result service_res = ResultSuccess;

    auto* server_session = static_cast<Kernel::KServerSession*>(session->GetNativeHandle());
    while (true) {
        session->GetContext()->SetIsDeferred(false);

        const u64 deferral_epoch = [this] {
            std::scoped_lock ll{m_deferred_list_mutex};
            return m_deferral_epoch;
        }();

        const bool det_mode = Core::Det::ModeActive();
        if (det_mode) {
            auto& context = *session->GetContext();
            const auto& manager = *session->GetManager();
            Core::Det::SetCurrentHostClient(
                context.GetThread().GetThreadId(),
                manager.HasSessionHandler() ? manager.SessionHandler().HandlerName() : "domain",
                context.GetCommand());
        }
        service_res =
            session->GetManager()->CompleteSyncRequest(server_session, *session->GetContext());
        if (det_mode) {
            Core::Det::SetCurrentHostClient(0);
        }
        if (!session->GetContext()->GetIsDeferred()) {
            break;
        }

        ASSERT_MSG(m_deferral_event != nullptr, "Request deferred without a deferral event");

        if (Core::Det::g_mode_requested) {
            server_session->DetUntrackCurrentRequest(m_system.Kernel());
        }

        server_session->SetClientClosedEvent(m_system.Kernel(), m_deferral_event);

        bool retire = false;
        bool run_again = false;
        {
            std::scoped_lock ll{m_deferred_list_mutex};
            retire = server_session->GetParent()->IsClientClosed();
            run_again = !retire && m_deferral_epoch != deferral_epoch;
            if (!retire && !run_again) {
                m_deferred_sessions.push_back(session);
            }
        }
        if (run_again) {
            continue;
        }
        if (retire) {
            this->RetireDeferredRequest(session);
        }
        R_SUCCEED();
    }

    res = server_session->SendReplyHLE(m_system.Kernel(), service_res == IPC::ResultSessionClosed);

    session->GetContext().reset();

    if (res == Kernel::ResultSessionClosed || service_res == IPC::ResultSessionClosed) {
        this->DestroySession(session);
        R_SUCCEED();
    }

    R_ASSERT(res);
    R_ASSERT(service_res);

    this->LinkToDeferredList(session);

    R_SUCCEED();
}

Result ServerManager::OnDeferralEvent() {
    m_deferral_event->Clear(m_system.Kernel());

    const auto deferrals = [&] {
        std::scoped_lock lk{m_deferred_list_mutex};
        ++m_deferral_epoch;
        return std::exchange(m_deferred_sessions, {});
    }();

    for (auto* session : deferrals) {
        const auto* server_session =
            static_cast<const Kernel::KServerSession*>(session->GetNativeHandle());
        if (server_session->GetParent()->IsClientClosed()) {
            this->RetireDeferredRequest(session);
        } else {
            R_ASSERT(this->CompleteSyncRequest(session));
        }
    }

    this->LinkToDeferredList(std::addressof(*m_deferral_holder));

    R_SUCCEED();
}

void ServerManager::RetireDeferredRequest(Session* session) {
    if (m_deferral_cancel_handler) {
        m_deferral_cancel_handler(*session->GetContext());
    }

    auto* server_session = static_cast<Kernel::KServerSession*>(session->GetNativeHandle());
    server_session->SendReplyHLE(m_system.Kernel(), true);

    this->DestroySession(session);
}

std::shared_ptr<SessionRequestManager> ServerManager::FindSessionManager(
    const Kernel::KServerSession* server_session) const {
    if (server_session == nullptr) {
        return nullptr;
    }
    std::scoped_lock lk{m_deferred_list_mutex};
    for (const auto& session : m_sessions) {
        if (session.GetNativeHandle() == server_session) {
            return session.GetManager();
        }
    }
    return nullptr;
}

bool ServerManager::HasPort(const Kernel::KServerPort* server_port) const {
    if (server_port == nullptr) {
        return false;
    }
    std::scoped_lock lk{m_deferred_list_mutex};
    for (const auto& port : m_servers) {
        if (port.GetNativeHandle() == server_port) {
            return true;
        }
    }
    return false;
}

bool ServerManager::TryAcceptSessionForPort(const Kernel::KServerPort* server_port) {
    if (server_port == nullptr) {
        return false;
    }
    Port* target_port = nullptr;
    {
        std::scoped_lock lk{m_deferred_list_mutex};
        for (auto& port : m_servers) {
            if (port.GetNativeHandle() == server_port) {
                target_port = &port;
                break;
            }
        }
    }
    if (target_port == nullptr) {
        return false;
    }
    auto* raw_port = static_cast<Kernel::KServerPort*>(target_port->GetNativeHandle());
    Kernel::KServerSession* server_session = raw_port->AcceptSession(m_system.Kernel());
    if (server_session == nullptr) {
        return false;
    }
    auto manager = std::make_shared<SessionRequestManager>(m_system.Kernel(), *this);
    manager->SetSessionHandler(target_port->CreateHandler());
    manager->SetRootCreationNode(
        MakeCreationNode(target_port->GetCreationKind(), target_port->GetServiceName()));
    this->RegisterSession(server_session, std::move(manager));
    return true;
}

void ServerManager::DestroySession(Session* session) {
    {
        std::scoped_lock lk{m_deferred_list_mutex};
        m_sessions.erase(m_sessions.iterator_to(*session));
    }

    delete session;
}

}
