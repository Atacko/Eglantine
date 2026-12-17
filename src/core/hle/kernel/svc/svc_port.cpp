// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/scope_exit.h"
#include "core/core.h"
#include "core/hle/kernel/k_client_port.h"
#include "core/hle/kernel/k_client_session.h"
#include "core/hle/kernel/k_light_client_session.h"
#include "core/hle/kernel/k_object_name.h"
#include "core/hle/kernel/k_port.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/kernel/svc.h"

namespace Kernel::Svc {

Result ConnectToNamedPort(Core::System& system, Handle* out, u64 user_name) {
    auto string_name =
        GetCurrentMemory(system.Kernel()).ReadCString(user_name, KObjectName::NameLengthMax);

    std::array<char, KObjectName::NameLengthMax> name{};
    std::strncpy(name.data(), string_name.c_str(), KObjectName::NameLengthMax - 1);

    R_UNLESS(name[sizeof(name) - 1] == '\x00', ResultOutOfRange);

    auto& handle_table = GetCurrentProcess(system.Kernel()).GetHandleTable();

    auto port = KObjectName::Find<KClientPort>(system.Kernel(), name.data());
    R_UNLESS(port.IsNotNull(), ResultNotFound);

    R_TRY(handle_table.Reserve(system.Kernel(), out));
    ON_RESULT_FAILURE {
        handle_table.Unreserve(system.Kernel(), *out);
    };

    KClientSession* session;
    R_TRY(port->CreateSession(system.Kernel(), std::addressof(session)));

    handle_table.Register(system.Kernel(), *out, session);
    session->Close(system.Kernel());

    R_SUCCEED();
}

Result CreatePort(Core::System& system, Handle* out_server, Handle* out_client,
                  int32_t max_sessions, bool is_light, uint64_t name) {
    auto& kernel = system.Kernel();

    R_UNLESS(max_sessions > 0, ResultOutOfRange);

    auto& handle_table = GetCurrentProcess(kernel).GetHandleTable();

    KPort* port = KPort::Create(kernel);
    R_UNLESS(port != nullptr, ResultOutOfResource);

    port->Initialize(system.Kernel(), max_sessions, is_light, name);

    SCOPE_EXIT {
        port->GetServerPort().Close(system.Kernel());
        port->GetClientPort().Close(system.Kernel());
    };

    KPort::Register(kernel, port);

    R_TRY(handle_table.Add(system.Kernel(), out_client, std::addressof(port->GetClientPort())));

    ON_RESULT_FAILURE {
        handle_table.Remove(system.Kernel(), *out_client);
    };

    R_RETURN(handle_table.Add(system.Kernel(), out_server, std::addressof(port->GetServerPort())));
}

Result ConnectToPort(Core::System& system, Handle* out, Handle port) {
    auto& handle_table = GetCurrentProcess(system.Kernel()).GetHandleTable();

    KScopedAutoObject client_port = handle_table.GetObject<KClientPort>(system.Kernel(), port);
    R_UNLESS(client_port.IsNotNull(), ResultInvalidHandle);

    R_TRY(handle_table.Reserve(system.Kernel(), out));
    ON_RESULT_FAILURE {
        handle_table.Unreserve(system.Kernel(), *out);
    };

    KAutoObject* session;
    if (client_port->IsLight(system.Kernel())) {
        R_TRY(client_port->CreateLightSession(system.Kernel(), reinterpret_cast<KLightClientSession**>(std::addressof(session))));
    } else {
        R_TRY(client_port->CreateSession(system.Kernel(), reinterpret_cast<KClientSession**>(std::addressof(session))));
    }

    handle_table.Register(system.Kernel(), *out, session);
    session->Close(system.Kernel());

    R_SUCCEED();
}

Result ManageNamedPort(Core::System& system, Handle* out_server_handle, uint64_t user_name, int32_t max_sessions) {
    auto string_name =
        GetCurrentMemory(system.Kernel()).ReadCString(user_name, KObjectName::NameLengthMax);

    std::array<char, KObjectName::NameLengthMax> name{};
    std::strncpy(name.data(), string_name.c_str(), KObjectName::NameLengthMax - 1);

    R_UNLESS(max_sessions >= 0, ResultOutOfRange);
    R_UNLESS(name[sizeof(name) - 1] == '\x00', ResultOutOfRange);

    if (max_sessions > 0) {
        auto& handle_table = GetCurrentProcess(system.Kernel()).GetHandleTable();

        KPort* port = KPort::Create(system.Kernel());
        R_UNLESS(port != nullptr, ResultOutOfResource);

        port->Initialize(system.Kernel(), max_sessions, false, 0);

        KPort::Register(system.Kernel(), port);

        SCOPE_EXIT {
            port->GetClientPort().Close(system.Kernel());
            port->GetServerPort().Close(system.Kernel());
        };

        R_TRY(handle_table.Add(system.Kernel(), out_server_handle, std::addressof(port->GetServerPort())));
        ON_RESULT_FAILURE {
            handle_table.Remove(system.Kernel(), *out_server_handle);
        };

        R_TRY(KObjectName::NewFromName(system.Kernel(), std::addressof(port->GetClientPort()),
                                       name.data()));
    } else  {
        ASSERT(max_sessions == 0);

        *out_server_handle = InvalidHandle;

        R_TRY(KObjectName::Delete<KClientPort>(system.Kernel(), name.data()));
    }

    R_SUCCEED();
}

Result ConnectToNamedPort64(Core::System& system, Handle* out_handle, uint64_t name) {
    R_RETURN(ConnectToNamedPort(system, out_handle, name));
}

Result CreatePort64(Core::System& system, Handle* out_server_handle, Handle* out_client_handle,
                    int32_t max_sessions, bool is_light, uint64_t name) {
    R_RETURN(
        CreatePort(system, out_server_handle, out_client_handle, max_sessions, is_light, name));
}

Result ManageNamedPort64(Core::System& system, Handle* out_server_handle, uint64_t name,
                         int32_t max_sessions) {
    R_RETURN(ManageNamedPort(system, out_server_handle, name, max_sessions));
}

Result ConnectToPort64(Core::System& system, Handle* out_handle, Handle port) {
    R_RETURN(ConnectToPort(system, out_handle, port));
}

Result ConnectToNamedPort64From32(Core::System& system, Handle* out_handle, uint32_t name) {
    R_RETURN(ConnectToNamedPort(system, out_handle, name));
}

Result CreatePort64From32(Core::System& system, Handle* out_server_handle,
                          Handle* out_client_handle, int32_t max_sessions, bool is_light,
                          uint32_t name) {
    R_RETURN(
        CreatePort(system, out_server_handle, out_client_handle, max_sessions, is_light, name));
}

Result ManageNamedPort64From32(Core::System& system, Handle* out_server_handle, uint32_t name,
                               int32_t max_sessions) {
    R_RETURN(ManageNamedPort(system, out_server_handle, name, max_sessions));
}

Result ConnectToPort64From32(Core::System& system, Handle* out_handle, Handle port) {
    R_RETURN(ConnectToPort(system, out_handle, port));
}

}
