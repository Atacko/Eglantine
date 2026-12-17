// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2024 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "core/core.h"
#include "core/hle/kernel/k_event.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/service/am/applet.h"
#include "core/hle/service/am/event_observer.h"
#include "core/hle/service/am/window_system.h"

namespace Service::AM {

enum class UserDataTag : u32 {
    WakeupEvent,
    AppletProcess,
};

EventObserver::EventObserver(Core::System& system, WindowSystem& window_system)
    : m_system(system), m_context(system, "am:EventObserver")
    , m_window_system(window_system)
    , m_wakeup_event(m_context)
    , m_wakeup_holder(m_wakeup_event.GetHandle())
{
    m_window_system.SetEventObserver(this);
    m_wakeup_holder.SetUserData(static_cast<uintptr_t>(UserDataTag::WakeupEvent));
    m_wakeup_holder.LinkToMultiWait(std::addressof(m_multi_wait));
    m_thread = std::jthread([this](std::stop_token stop_token) {
        Common::SetCurrentThreadName("am:EventObserver");
        while (!stop_token.stop_requested()) {
            auto* signaled_holder = this->WaitSignaled(stop_token);
            if (!signaled_holder)
                break;
            this->Process(signaled_holder);
        }
    });
}

EventObserver::~EventObserver() {
    if (m_thread.joinable()) {
        m_thread.request_stop();
        m_wakeup_event.Signal(m_system.Kernel());
        m_thread.join();
    }

    auto it = m_process_holder_list.begin();
    while (it != m_process_holder_list.end()) {
        auto* const holder = std::addressof(*it);

        it = m_process_holder_list.erase(it);

        delete holder;
    }
}

void EventObserver::TrackAppletProcess(const std::shared_ptr<Applet>& applet) {
    auto* const process = applet->process->GetHandle();
    if (!process) {
        return;
    }

    auto* holder = new ProcessHolder(m_system.Kernel(), applet, process);
    holder->SetUserData(static_cast<uintptr_t>(UserDataTag::AppletProcess));

    {
        std::scoped_lock lk{m_lock};
        m_process_holder_list.push_back(*holder);
        holder->LinkToMultiWait(std::addressof(m_deferred_wait_list));
    }

    m_wakeup_event.Signal(m_system.Kernel());
}

void EventObserver::RequestUpdate() {
    m_wakeup_event.Signal(m_system.Kernel());
}

void EventObserver::LinkDeferred() {
    std::scoped_lock lk{m_lock};
    m_multi_wait.MoveAll(std::addressof(m_deferred_wait_list));
}

MultiWaitHolder* EventObserver::WaitSignaled(std::stop_token stop_token) {
    while (true) {
        this->LinkDeferred();

        if (stop_token.stop_requested()) {
            return nullptr;
        }

        auto* selected = m_multi_wait.WaitAny(m_system.Kernel());
        if (selected != std::addressof(m_wakeup_holder)) {
            selected->UnlinkFromMultiWait();
        }

        return selected;
    }
}

void EventObserver::Process(MultiWaitHolder* holder) {
    switch (static_cast<UserDataTag>(holder->GetUserData())) {
    case UserDataTag::WakeupEvent:
        this->OnWakeupEvent(holder);
        break;
    case UserDataTag::AppletProcess:
        this->OnProcessEvent(static_cast<ProcessHolder*>(holder));
        break;
    default:
        UNREACHABLE();
    }
}

void EventObserver::OnWakeupEvent(MultiWaitHolder* holder) {
    m_wakeup_event.Clear(m_system.Kernel());

    m_window_system.Update();
}

void EventObserver::OnProcessEvent(ProcessHolder* holder) {
    const auto applet = holder->GetApplet();
    {
        std::scoped_lock lk{m_lock, applet->lock};
        auto& process = *applet->process;
        if (holder->GetNativeHandle() != process.GetHandle()) {
            this->DestroyAppletProcessHolderLocked(holder);
            return;
        }
        if (process.IsTerminated()) {
            this->DestroyAppletProcessHolderLocked(holder);
        } else {
            process.ResetSignal();

            holder->LinkToMultiWait(std::addressof(m_deferred_wait_list));
        }

        applet->is_process_running = process.IsRunning();
    }

    m_window_system.Update();
}

void EventObserver::DestroyAppletProcessHolderLocked(ProcessHolder* holder) {
    m_process_holder_list.erase(m_process_holder_list.iterator_to(*holder));
    delete holder;
}

}
