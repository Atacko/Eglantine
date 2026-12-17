// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/scope_exit.h"
#include "core/core.h"
#include "core/hle/kernel/k_light_session.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/kernel/k_scoped_resource_reservation.h"
#include "core/hle/kernel/k_server_port.h"
#include "core/hle/kernel/k_session.h"
#include "core/hle/kernel/svc.h"

namespace Kernel::Svc {
namespace {

template <typename T>
Result CreateSession(Core::System& system, Handle* out_server, Handle* out_client, uint64_t name) {
    auto& process = GetCurrentProcess(system.Kernel());
    auto& handle_table = process.GetHandleTable();

    T* session;

    KScopedResourceReservation session_reservation(system.Kernel(), std::addressof(process),
                                                   LimitableResource::SessionCountMax);
    if (session_reservation.Succeeded()) {
        session = T::Create(system.Kernel());
    } else {
        R_THROW(ResultLimitReached);




    }

    R_UNLESS(session != nullptr, ResultOutOfResource);

    session->Initialize(system.Kernel(), nullptr, name);

    session_reservation.Commit();

    SCOPE_EXIT {
        session->GetClientSession().Close(system.Kernel());
        session->GetServerSession().Close(system.Kernel());
    };

    T::Register(system.Kernel(), session);

    R_TRY(handle_table.Add(system.Kernel(), out_server, std::addressof(session->GetServerSession())));

    ON_RESULT_FAILURE {
        handle_table.Remove(system.Kernel(), *out_server);
    };

    R_RETURN(handle_table.Add(system.Kernel(), out_client, std::addressof(session->GetClientSession())));
}

}

Result CreateSession(Core::System& system, Handle* out_server, Handle* out_client, bool is_light,
                     u64 name) {
    if (is_light) {
        R_RETURN(CreateSession<KLightSession>(system, out_server, out_client, name));
    } else {
        R_RETURN(CreateSession<KSession>(system, out_server, out_client, name));
    }
}

Result AcceptSession(Core::System& system, Handle* out, Handle port_handle) {
    auto& handle_table = GetCurrentProcess(system.Kernel()).GetHandleTable();

    KScopedAutoObject port = handle_table.GetObject<KServerPort>(system.Kernel(), port_handle);
    R_UNLESS(port.IsNotNull(), ResultInvalidHandle);

    R_TRY(handle_table.Reserve(system.Kernel(), out));
    ON_RESULT_FAILURE {
        handle_table.Unreserve(system.Kernel(), *out);
    };

    KAutoObject* session;
    if (port->IsLight(system.Kernel())) {
        session = port->AcceptLightSession(system.Kernel());
    } else {
        session = port->AcceptSession(system.Kernel());
    }

    R_UNLESS(session != nullptr, ResultNotFound);

    handle_table.Register(system.Kernel(), *out, session);
    session->Close(system.Kernel());

    R_SUCCEED();
}

Result CreateSession64(Core::System& system, Handle* out_server_session_handle,
                       Handle* out_client_session_handle, bool is_light, uint64_t name) {
    R_RETURN(CreateSession(system, out_server_session_handle, out_client_session_handle, is_light,
                           name));
}

Result AcceptSession64(Core::System& system, Handle* out_handle, Handle port) {
    R_RETURN(AcceptSession(system, out_handle, port));
}

Result CreateSession64From32(Core::System& system, Handle* out_server_session_handle,
                             Handle* out_client_session_handle, bool is_light, uint32_t name) {
    R_RETURN(CreateSession(system, out_server_session_handle, out_client_session_handle, is_light,
                           name));
}

Result AcceptSession64From32(Core::System& system, Handle* out_handle, Handle port) {
    R_RETURN(AcceptSession(system, out_handle, port));
}

}
