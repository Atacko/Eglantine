// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <fmt/format.h>

#include "common/logging.h"
#include "common/scope_exit.h"
#include "common/uuid.h"
#include "core/core.h"
#include "core/file_sys/fs_save_data_types.h"
#include "core/hle/ipc.h"
#include "core/hle/kernel/k_auto_object.h"
#include "core/hle/kernel/k_client_port.h"
#include "core/hle/kernel/k_client_session.h"
#include "core/hle/kernel/k_event.h"
#include "core/hle/kernel/k_handle_table.h"
#include "core/hle/kernel/k_light_client_session.h"
#include "core/hle/kernel/k_light_session.h"
#include "core/hle/kernel/k_memory_block.h"
#include "core/hle/kernel/k_object_name.h"
#include "core/hle/kernel/k_port.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/kernel/k_process_page_table.h"
#include "core/hle/kernel/k_readable_event.h"
#include "core/hle/kernel/k_resource_limit.h"
#include "core/hle/kernel/k_scheduler.h"
#include "core/hle/kernel/k_scoped_resource_reservation.h"
#include "core/hle/kernel/k_transfer_memory.h"
#include "core/hle/kernel/k_server_port.h"
#include "core/hle/kernel/k_server_session.h"
#include "core/hle/kernel/k_session.h"
#include "core/hle/kernel/k_shared_memory.h"
#include "core/hle/kernel/k_shared_memory_info.h"
#include "core/hle/kernel/k_thread.h"
#include "core/hle/kernel/kernel.h"
#include "core/hle/kernel/svc_common.h"
#include "core/hle/result.h"
#include "core/hle/service/acc/profile_manager.h"
#include "core/hle/service/filesystem/filesystem.h"
#include "core/hle/service/hle_ipc.h"
#include "core/hle/service/nx2_streamplay.h"
#include "core/hle/service/nx2_stub_interface.h"
#include "core/hle/service/server_manager.h"
#include "core/hle/service/sm/sm.h"
#include "core/savestate/page_table_state.h"
#include "core/savestate/service_inventory.h"

namespace Core::SaveState::ServiceInventory {

namespace {

using Common::SaveState::Archive;

struct DomainObjectEntry {
    u32 object_id = 0;
    std::string handler_name;
};

struct SessionEntry {
    u32 handle = 0;
    u16 class_token = 0;
    u8 is_domain = 0;
    u8 is_closed = 0;
    std::string object_type;
    std::string port_name;
    std::string handler_name;
    std::vector<DomainObjectEntry> domain_objects;
};

struct ObjectCountEntry {
    u16 class_token = 0;
    u32 count = 0;
    std::string type_name;
};

struct SavedIpcRequest {
    u8 is_tipc = 0;
    u8 is_domain_request = 0;
    u8 has_unsupported_input = 0;
    u32 command_id = 0;
    std::vector<u32> cmd_buf;
    std::vector<std::vector<u8>> buffer_x;
    std::vector<std::vector<u8>> buffer_a;
    std::vector<Service::CapturedTransferMemory> transfer_memory;
};

struct SavedCreationNode {
    u32 node_id = 0;
    u8 kind = 0;
    u32 parent_node_id = 0;
    u32 parent_setup_count = 0;
    u8 result_kind = 0;
    u16 result_index = 0;
    std::string name;
    SavedIpcRequest request;
    std::vector<SavedIpcRequest> setup_commands;
};

struct SavedDomainObject {
    u32 object_id = 0;
    u32 node_id = 0;
    std::string handler_name;
};

struct SavedSessionHandle {
    u32 handle = 0;
    u32 session_instance_id = 0;
    u32 node_id = 0;
    u8 is_primary = 0;
};

struct SavedSessionGroup {
    u32 group_id = 0;
    u32 root_node_id = 0;
    u8 is_domain = 0;
    u8 is_initialized_for_sm = 0;
    u32 domain_handler_count = 0;
    std::vector<SavedSessionHandle> handles;
    std::vector<SavedDomainObject> domain_objects;
};

struct SavedKernelObjectEntry {
    u32 handle = 0;
    u16 class_token = 0;
    u32 node_id = 0;
    u32 object_instance_id = 0;
    u8 is_signaled = 0;
    std::string type_name;
};

struct SavedEventHandle {
    u32 handle = 0;
    u8 is_event = 0;
    std::string type_name;
};

struct SavedEventGroup {
    u32 event_group_id = 0;
    u8 is_signaled = 0;
    std::vector<SavedEventHandle> handles;
};

struct SavedSharedMappingEntry {
    u64 address = 0;
    u64 size = 0;
    u32 permission = 0;
    u32 node_id = 0;
    u32 object_instance_id = 0;
};

struct ServiceInventorySnapshot {
    u32 pointer_buffer_size = 0;
    std::vector<SessionEntry> sessions;
    std::vector<ObjectCountEntry> counts;
    std::vector<SavedCreationNode> creation_nodes;
    std::vector<SavedSessionGroup> session_groups;
    std::vector<SavedKernelObjectEntry> kernel_objects;
    std::vector<SavedEventGroup> event_groups;
    std::vector<SavedSharedMappingEntry> shared_mappings;
    std::vector<std::string> unsupported_entries;
};

struct ValidatedHandleInfo {
    u16 class_token = 0;
    std::string type_name;
};

struct ValidatedSessionBinding {
    bool is_domain = false;
    std::string session_handler_name;
    std::unordered_map<u32, std::string> domain_handlers;
};

struct ValidatedState {
    std::unordered_map<u32, ValidatedHandleInfo> handles;
    std::unordered_map<u32, ValidatedSessionBinding> sessions;
    u32 audio_out_events = 0;
    u32 audsmx_events = 0;
    u32 nx2_vi2_events = 0;
    u32 gsv_syncpt_events = 0;
    u32 vdec_events = 0;
};

std::mutex g_validated_mutex;
std::optional<ValidatedState> g_validated;

struct HandleBits {
    u16 index = 0;
    u16 linear_id = 0;
    u8 reserved = 0;
};

HandleBits DecodeHandleBits(u32 handle) {
    return HandleBits{
        .index = static_cast<u16>(handle & 0x7FFFU),
        .linear_id = static_cast<u16>((handle >> 15) & 0x7FFFU),
        .reserved = static_cast<u8>((handle >> 30) & 0x3U),
    };
}

std::optional<Kernel::Svc::MemoryPermission> ToSvcSharedPermission(
    Kernel::KMemoryPermission perm) {
    switch (perm) {
    case Kernel::KMemoryPermission::UserRead:
        return Kernel::Svc::MemoryPermission::Read;
    case Kernel::KMemoryPermission::UserReadWrite:
        return Kernel::Svc::MemoryPermission::ReadWrite;
    default:
        return std::nullopt;
    }
}

bool CheckVectorCount(Archive& ar, u32& count, std::size_t min_elem_bytes) {
    ar.Do(count);
    if (!ar.Ok()) {
        return false;
    }
    if (min_elem_bytes > 0 && count > ar.Remaining() / min_elem_bytes) {
        ar.Fail("SVCI count exceeds remaining archive bytes");
        return false;
    }
    return true;
}

template <typename Fn>
void SerializeVector(Archive& ar, auto& vec, std::size_t min_elem_bytes, Fn&& fn) {
    if (ar.IsWriting()) {
        u32 count = static_cast<u32>(vec.size());
        ar.Do(count);
        for (auto& elem : vec) {
            fn(elem);
        }
    } else {
        u32 count = 0;
        if (!CheckVectorCount(ar, count, min_elem_bytes)) {
            return;
        }
        vec.resize(count);
        for (auto& elem : vec) {
            fn(elem);
            if (!ar.Ok()) {
                return;
            }
        }
    }
}

void SerializeIpcRequest(Archive& ar, SavedIpcRequest& req) {
    ar.Do(req.is_tipc);
    ar.Do(req.is_domain_request);
    ar.Do(req.has_unsupported_input);
    ar.Do(req.command_id);

    SerializeVector(ar, req.cmd_buf, sizeof(u32), [&](u32& w) { ar.Do(w); });
    SerializeVector(ar, req.buffer_x, sizeof(u32), [&](std::vector<u8>& buf) {
        SerializeVector(ar, buf, sizeof(u8), [&](u8& b) { ar.Do(b); });
    });
    SerializeVector(ar, req.buffer_a, sizeof(u32), [&](std::vector<u8>& buf) {
        SerializeVector(ar, buf, sizeof(u8), [&](u8& b) { ar.Do(b); });
    });
    SerializeVector(ar, req.transfer_memory, sizeof(u16) + sizeof(u64) * 2 + sizeof(u32),
                    [&](Service::CapturedTransferMemory& tm) {
                        ar.Do(tm.copy_index);
                        ar.Do(tm.address);
                        ar.Do(tm.size);
                        ar.Do(tm.permission);
                    });
}

void SerializeV1Snapshot(Archive& ar, ServiceInventorySnapshot& snapshot) {
    SerializeVector(ar, snapshot.sessions, sizeof(u32) * 3, [&](SessionEntry& s) {
        ar.Do(s.handle);
        ar.Do(s.class_token);
        ar.Do(s.is_domain);
        ar.Do(s.is_closed);
        ar.Do(s.object_type);
        ar.Do(s.port_name);
        ar.Do(s.handler_name);
        SerializeVector(ar, s.domain_objects, sizeof(u32) * 2, [&](DomainObjectEntry& d) {
            ar.Do(d.object_id);
            ar.Do(d.handler_name);
        });
    });

    SerializeVector(ar, snapshot.counts, sizeof(u16) + sizeof(u32) * 2, [&](ObjectCountEntry& c) {
        ar.Do(c.class_token);
        ar.Do(c.count);
        ar.Do(c.type_name);
    });
}

Result SerializeSnapshot(Archive& ar, ServiceInventorySnapshot& snapshot, u32 version) {
    if (version == 1) {
        SerializeV1Snapshot(ar, snapshot);
        return ar.Ok() ? Result::Success : Result::Corrupt;
    }
    if (version != Version) {
        return Result::Unsupported;
    }

    ar.Do(snapshot.pointer_buffer_size);
    SerializeV1Snapshot(ar, snapshot);
    if (!ar.Ok()) {
        return Result::Corrupt;
    }

    SerializeVector(ar, snapshot.creation_nodes, sizeof(u32) * 4, [&](SavedCreationNode& n) {
        ar.Do(n.node_id);
        ar.Do(n.kind);
        ar.Do(n.parent_node_id);
        ar.Do(n.parent_setup_count);
        ar.Do(n.result_kind);
        ar.Do(n.result_index);
        ar.Do(n.name);
        if (n.kind == static_cast<u8>(Service::CreationKind::IpcCommand)) {
            SerializeIpcRequest(ar, n.request);
        }
        SerializeVector(ar, n.setup_commands, sizeof(u32) * 3,
                        [&](SavedIpcRequest& req) { SerializeIpcRequest(ar, req); });
    });

    SerializeVector(ar, snapshot.session_groups, sizeof(u32) * 5, [&](SavedSessionGroup& g) {
        ar.Do(g.group_id);
        ar.Do(g.root_node_id);
        ar.Do(g.is_domain);
        ar.Do(g.is_initialized_for_sm);
        ar.Do(g.domain_handler_count);
        SerializeVector(ar, g.handles, sizeof(u32) * 3 + sizeof(u8), [&](SavedSessionHandle& h) {
            ar.Do(h.handle);
            ar.Do(h.session_instance_id);
            ar.Do(h.node_id);
            ar.Do(h.is_primary);
        });
        SerializeVector(ar, g.domain_objects, sizeof(u32) * 3, [&](SavedDomainObject& d) {
            ar.Do(d.object_id);
            ar.Do(d.node_id);
            ar.Do(d.handler_name);
        });
    });

    SerializeVector(ar, snapshot.kernel_objects, sizeof(u32) * 4 + sizeof(u16),
                    [&](SavedKernelObjectEntry& o) {
                        ar.Do(o.handle);
                        ar.Do(o.class_token);
                        ar.Do(o.node_id);
                        ar.Do(o.object_instance_id);
                        ar.Do(o.is_signaled);
                        ar.Do(o.type_name);
                    });

    SerializeVector(ar, snapshot.event_groups, sizeof(u32) * 2 + sizeof(u8),
                    [&](SavedEventGroup& eg) {
                        ar.Do(eg.event_group_id);
                        ar.Do(eg.is_signaled);
                        SerializeVector(ar, eg.handles, sizeof(u32) * 2 + sizeof(u8),
                                        [&](SavedEventHandle& eh) {
                                            ar.Do(eh.handle);
                                            ar.Do(eh.is_event);
                                            ar.Do(eh.type_name);
                                        });
                    });

    SerializeVector(ar, snapshot.shared_mappings, sizeof(u64) * 2 + sizeof(u32) * 3,
                    [&](SavedSharedMappingEntry& m) {
                        ar.Do(m.address);
                        ar.Do(m.size);
                        ar.Do(m.permission);
                        ar.Do(m.node_id);
                        ar.Do(m.object_instance_id);
                    });

    SerializeVector(ar, snapshot.unsupported_entries, sizeof(u32),
                    [&](std::string& s) { ar.Do(s); });

    return ar.Ok() ? Result::Success : Result::Corrupt;
}

std::string ResolvePortName(Core::System& system, const Kernel::KClientPort* client_port) {
    if (client_port == nullptr) {
        return {};
    }
    if (auto name = system.ServiceManager().FindServiceName(client_port)) {
        return *name;
    }
    if (auto sm_port = Kernel::KObjectName::Find<Kernel::KClientPort>(system.Kernel(), "sm:");
        sm_port.GetPointerUnsafe() == client_port) {
        return "sm:";
    }
    return {};
}

SavedIpcRequest ConvertCapturedRequest(const Service::CapturedIpcRequest& src) {
    SavedIpcRequest dst{};
    dst.is_tipc = src.is_tipc ? 1 : 0;
    dst.is_domain_request = src.is_domain_request ? 1 : 0;
    dst.has_unsupported_input = src.has_unsupported_input ? 1 : 0;
    dst.command_id = src.command_id;
    dst.cmd_buf = src.cmd_buf;
    dst.buffer_x = src.buffer_x;
    dst.buffer_a = src.buffer_a;
    dst.transfer_memory = src.transfer_memory;
    return dst;
}

Service::CapturedIpcRequest ToRuntimeRequest(const SavedIpcRequest& src) {
    Service::CapturedIpcRequest dst{};
    dst.is_tipc = src.is_tipc != 0;
    dst.is_domain_request = src.is_domain_request != 0;
    dst.has_unsupported_input = src.has_unsupported_input != 0;
    dst.command_id = src.command_id;
    dst.cmd_buf = src.cmd_buf;
    dst.buffer_x = src.buffer_x;
    dst.buffer_a = src.buffer_a;
    dst.transfer_memory = src.transfer_memory;
    return dst;
}

void PopulateFromServerSession(Core::System& system, const Kernel::KServerSession* server_session,
                               SessionEntry& out) {
    auto manager = system.Kernel().FindSessionRequestManager(server_session);
    if (!manager) {
        return;
    }

    out.is_domain = manager->IsDomain() ? 1 : 0;
    if (manager->HasSessionHandler()) {
        const char* name = manager->SessionHandler().HandlerName();
        if (name != nullptr) {
            out.handler_name = name;
        }
    }

    if (out.is_domain) {
        const std::size_t count = manager->DomainHandlerCount();
        for (std::size_t i = 0; i < count; ++i) {
            if (auto handler = manager->DomainHandler(i).lock()) {
                const char* hname = handler->HandlerName();
                out.domain_objects.push_back(DomainObjectEntry{
                    .object_id = static_cast<u32>(i + 1),
                    .handler_name = hname != nullptr ? std::string{hname} : std::string{},
                });
            }
        }
    }
}

void TryInspectSessionLike(Core::System& system, Kernel::KAutoObject* obj, Kernel::Handle handle,
                           SessionEntry& out) {
    const auto& type_obj = obj->GetTypeObj();
    out.handle = handle;
    out.class_token = type_obj.GetClassToken();
    out.object_type = type_obj.GetName();

    if (auto* cs = obj->DynamicCast<Kernel::KClientSession*>()) {
        if (const auto* parent = cs->GetParent()) {
            out.is_closed = parent->IsClientClosed() || parent->IsServerClosed() ? 1 : 0;
            out.port_name = ResolvePortName(system, parent->GetParent());
            PopulateFromServerSession(system, &parent->GetServerSession(), out);
        }
        return;
    }

    if (auto* s = obj->DynamicCast<Kernel::KSession*>()) {
        out.is_closed = s->IsClientClosed() || s->IsServerClosed() ? 1 : 0;
        out.port_name = ResolvePortName(system, s->GetParent());
        PopulateFromServerSession(system, &s->GetServerSession(), out);
        return;
    }

    if (auto* ss = obj->DynamicCast<Kernel::KServerSession*>()) {
        if (const auto* parent = ss->GetParent()) {
            out.is_closed = parent->IsClientClosed() || parent->IsServerClosed() ? 1 : 0;
            out.port_name = ResolvePortName(system, parent->GetParent());
        }
        PopulateFromServerSession(system, ss, out);
        return;
    }

    if (auto* lcs = obj->DynamicCast<Kernel::KLightClientSession*>()) {
        if (const auto* parent = lcs->GetParent()) {
            out.is_closed = parent->IsClientClosed() || parent->IsServerClosed() ? 1 : 0;
            out.port_name = ResolvePortName(system, parent->GetParent());
        }
        return;
    }

    if (auto* cp = obj->DynamicCast<Kernel::KClientPort*>()) {
        out.port_name = ResolvePortName(system, cp);
        return;
    }

    if (auto* sp = obj->DynamicCast<Kernel::KServerPort*>()) {
        if (const auto* parent = sp->GetParent()) {
            out.port_name = ResolvePortName(system, &parent->GetClientPort());
        }
    }
}

bool IsSessionLikeToken(u16 token) {
    return token == Kernel::KClientSession::GetStaticTypeObj().GetClassToken() ||
           token == Kernel::KSession::GetStaticTypeObj().GetClassToken() ||
           token == Kernel::KServerSession::GetStaticTypeObj().GetClassToken() ||
           token == Kernel::KLightClientSession::GetStaticTypeObj().GetClassToken() ||
           token == Kernel::KLightSession::GetStaticTypeObj().GetClassToken() ||
           token == Kernel::KLightServerSession::GetStaticTypeObj().GetClassToken() ||
           token == Kernel::KClientPort::GetStaticTypeObj().GetClassToken() ||
           token == Kernel::KServerPort::GetStaticTypeObj().GetClassToken();
}

struct StateDisposition {
    bool re_derivable = false;
    const char* reason = "";
};

StateDisposition ClassifyServiceState(std::string_view name) {
    if (name == "sm:") {
        return {true, "Initialize/RegisterClient flag restored"};
    }
    if (name == "lm" || name == "ILogger") {
        return {true, "logging sink only; no persistent guest state"};
    }
    if (name == "aoc:u" || name == "IAddOnContentManager") {
        return {true, "static DLC queries and add-on change event"};
    }
    if (name == "pctl" || name == "IParentalControlServiceFactory" ||
        name == "IParentalControlService") {
        return {true, "stateless factory / parental restriction queries"};
    }
    if (name == "ectx:aw" || name == "IServiceForSystem") {
        return {true, "stateless context status interface"};
    }
    if (name == "time:u" || name == "time:s" || name == "time:a" ||
        name == "ITimeZoneService" || name == "IStaticService") {
        return {true, "uses fresh TimeSharedMem and host/steady clocks"};
    }
    if (name == "acc:u0" || name == "acc:u1" || name == "IAccountServiceForApplication" ||
        name == "IManagerForApplication") {
        return {true, "rebuilt by InitializeApplicationInfo setup replay"};
    }
    if (name == "hid" || name == "IHidServer" || name == "IAppletResource") {
        return {true, "HID shared memory rebuilt by IAppletResource and driven by live input"};
    }
    if (name.starts_with("nx2:")) {
        return {false, "NX2 GPU/display/syncpt/GSV/nvdrv service C++ state NOT serialized"};
    }
    if (name == "fsp-srv" || name == "IFileSystemProxy" || name == "IFileSystem" ||
        name == "IFile" || name == "IStorage" || name == "ISaveDataInfoReader") {
        return {false, "open file/storage/save cursors and handles NOT serialized"};
    }
    if (name == "aud:u" || name == "audout:u" || name == "IAudioOut" || name == "audren:u" ||
        name == "IAudioRenderer" || name == "IAudioDevice" || name == "hwopus" ||
        name == "IHardwareOpusDecoder") {
        return {false, "audio buffers, voices, renderer state, and decoder context NOT serialized"};
    }
    if (name == "appletOE" || name == "IApplicationProxy" || name == "ISelfController" ||
        name == "ICommonStateGetter" || name == "IWindowController" ||
        name == "IAudioController" || name == "IDisplayController" ||
        name == "ILibraryAppletCreator" || name == "IApplicationFunctions" ||
        name == "IDebugFunctions" || name == "IProcessWindingController" ||
        name == "IAppletCommonFunctions") {
        return {false, "applet focus/operation mode/messages and lifecycle state NOT serialized"};
    }
    return {false, "service C++ state NOT serialized (conservative default)"};
}

void LogInventorySummary(const ServiceInventorySnapshot& snapshot) {
    std::map<std::string, u32> by_service;
    u32 total_domain_objects = 0;
    for (const auto& s : snapshot.sessions) {
        std::string label;
        if (!s.port_name.empty()) {
            label = s.port_name;
        } else if (!s.handler_name.empty()) {
            label = s.handler_name;
        } else {
            label = s.object_type;
        }
        ++by_service[label];
        total_domain_objects += static_cast<u32>(s.domain_objects.size());
    }

    std::string service_summary;
    for (const auto& [label, count] : by_service) {
        if (!service_summary.empty()) {
            service_summary += ", ";
        }
        if (count > 1) {
            service_summary += fmt::format("{}({})", label, count);
        } else {
            service_summary += label;
        }
    }

    std::string other_summary;
    for (const auto& c : snapshot.counts) {
        if (IsSessionLikeToken(c.class_token)) {
            continue;
        }
        if (!other_summary.empty()) {
            other_summary += ", ";
        }
        other_summary += fmt::format("{}={}", c.type_name, c.count);
    }

    LOG_INFO(Core,
             "Save state: SVCI {} sessions ({} domain objects), {} creation nodes, {} shared "
             "mappings, {} event groups, other handles [{}], services [{}]",
             snapshot.sessions.size(), total_domain_objects, snapshot.creation_nodes.size(),
             snapshot.shared_mappings.size(), snapshot.event_groups.size(), other_summary,
             service_summary);
}

void LogAppliedServiceDisposition(const ServiceInventorySnapshot& snapshot) {
    std::set<std::string> service_names;
    for (const auto& s : snapshot.sessions) {
        if (!s.port_name.empty()) {
            service_names.insert(s.port_name);
        } else if (!s.handler_name.empty()) {
            service_names.insert(s.handler_name);
        }
        for (const auto& d : s.domain_objects) {
            if (!d.handler_name.empty()) {
                service_names.insert(d.handler_name);
            }
        }
    }
    for (const auto& n : snapshot.creation_nodes) {
        if (!n.name.empty()) {
            service_names.insert(n.name);
        }
    }

    for (const auto& name : service_names) {
        const auto disp = ClassifyServiceState(name);
        if (disp.re_derivable) {
            LOG_INFO(Core, "SVCI state summary [re-derivable]: {} ({})", name, disp.reason);
        } else {
            LOG_WARNING(Core, "SVCI state summary [NOT RESTORED - needs serializer]: {} ({})",
                        name, disp.reason);
        }
    }
}

void YieldForServices(Core::System& system) {
    (void)system;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

bool TryFindNamedPortOrService(Core::System& system, Kernel::KernelCore& kernel, u8 kind,
                               const std::string& name, bool wait_for_service,
                               Kernel::KScopedAutoObject<Kernel::KClientPort>& out_port) {
    constexpr auto kMaxWait = std::chrono::milliseconds(5000);
    const auto deadline = std::chrono::steady_clock::now() + kMaxWait;

    while (true) {
        if (kind == static_cast<u8>(Service::CreationKind::NamedPort)) {
            out_port = Kernel::KObjectName::Find<Kernel::KClientPort>(kernel, name.c_str());
            if (out_port.IsNotNull()) {
                return true;
            }
        } else if (kind == static_cast<u8>(Service::CreationKind::SmService)) {
            Kernel::KClientPort* raw_port = nullptr;
            if (system.ServiceManager().GetServicePort(&raw_port, name).IsSuccess() &&
                raw_port != nullptr) {
                raw_port->Open(kernel);
                out_port = Kernel::KScopedAutoObject<Kernel::KClientPort>{kernel, raw_port};
                return true;
            }
        } else {
            return false;
        }

        if (!wait_for_service || std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        YieldForServices(system);
    }
}

bool SaveOpenIsInScope(Core::System& system, Kernel::KProcess& process,
                       const SavedIpcRequest& request) {
    constexpr std::size_t AttributeOffset = 8;
    const auto bytes =
        EncodedCmifArgumentBytes(request.cmd_buf, request.is_domain_request != 0, 0,
                                 AttributeOffset + sizeof(FileSys::SaveDataAttribute));
    if (!bytes) {
        return false;
    }
    const auto space = static_cast<FileSys::SaveDataSpaceId>((*bytes)[0]);
    FileSys::SaveDataAttribute attribute{};
    std::memcpy(&attribute, bytes->data() + AttributeOffset, sizeof(attribute));
    if (space != FileSys::SaveDataSpaceId::User && space != FileSys::SaveDataSpaceId::SdUser &&
        space != FileSys::SaveDataSpaceId::Temporary) {
        return false;
    }
    if (attribute.program_id != 0 && attribute.program_id != process.GetProgramId()) {
        return false;
    }
    if (attribute.system_save_data_id != 0) {
        return false;
    }
    switch (attribute.type) {
    case FileSys::SaveDataType::Account: {
        Common::UUID user{};
        std::memcpy(user.uuid.data(), &attribute.user_id, sizeof(attribute.user_id));
        if (!system.GetProfileManager().UserExists(user)) {
            return false;
        }
        break;
    }
    case FileSys::SaveDataType::Device:
    case FileSys::SaveDataType::Temporary:
    case FileSys::SaveDataType::Cache:
        if (attribute.user_id != FileSys::InvalidUserId) {
            return false;
        }
        break;
    default:
        return false;
    }
    return system.GetFileSystemController().SaveDataExists(process.GetProcessId(), space,
                                                           attribute);
}

bool RequestEncodesCommand(const SavedIpcRequest& req) {
    return ServiceInventory::EncodedCommandMatches(req.cmd_buf, req.command_id, req.is_tipc != 0,
                                                   req.is_domain_request != 0);
}


Result ValidateSnapshot(Core::System& system, const ServiceInventorySnapshot& snapshot) {
    auto* process = system.ApplicationProcess();
    if (process == nullptr) {
        return Result::NoApplication;
    }
    auto& kernel = system.Kernel();
    auto& handle_table = process->GetHandleTable();
    const auto kthread_token = Kernel::KThread::GetStaticTypeObj().GetClassToken();
    const auto kclient_session_token = Kernel::KClientSession::GetStaticTypeObj().GetClassToken();
    const auto kevent_token = Kernel::KEvent::GetStaticTypeObj().GetClassToken();
    const auto kreadable_token = Kernel::KReadableEvent::GetStaticTypeObj().GetClassToken();
    const auto kshmem_token = Kernel::KSharedMemory::GetStaticTypeObj().GetClassToken();

    if (!snapshot.unsupported_entries.empty()) {
        for (const auto& reason : snapshot.unsupported_entries) {
            LOG_ERROR(Core, "Save state: SVCI refuses fresh-boot load: {}", reason);
        }
        return Result::Unsupported;
    }

    for (const auto& s : snapshot.sessions) {
        if (s.class_token != kclient_session_token) {
            LOG_ERROR(Core,
                      "Save state: SVCI refuses unsupported session-like handle {:#x} ({})",
                      s.handle, s.object_type);
            return Result::Unsupported;
        }
        if (s.is_closed != 0) {
            LOG_ERROR(Core,
                      "Save state: SVCI refuses closed KClientSession handle {:#x} (port={})",
                      s.handle, s.port_name);
            return Result::Unsupported;
        }
    }

    if (snapshot.creation_nodes.empty() && !snapshot.session_groups.empty()) {
        LOG_ERROR(Core, "Save state: SVCI has sessions without creation records");
        return Result::LayoutMismatch;
    }

    std::unordered_map<u32, const SavedCreationNode*> node_by_id;
    node_by_id.reserve(snapshot.creation_nodes.size());
    u32 audio_out_events = 0;
    u32 audsmx_events = 0;
    std::unordered_set<u32> vi2_sessions;
    u32 gsv_syncpt_events = 0;
    u32 vdec_events = 0;
    u32 needed_sessions = 0;

    for (const auto& n : snapshot.creation_nodes) {
        if (n.node_id == 0 || n.parent_node_id == n.node_id ||
            (n.kind != static_cast<u8>(Service::CreationKind::IpcCommand) &&
             n.parent_node_id != 0) ||
            !node_by_id.emplace(n.node_id, &n).second) {
            LOG_ERROR(Core, "Save state: SVCI has invalid or duplicate creation node_id {}",
                      n.node_id);
            return Result::Corrupt;
        }

        if (n.name == "IAudioOut") {
            ++audio_out_events;
        }
        if (n.name == "nx2:audsmx:u:session") {
            ++audsmx_events;
        }
        if (n.name == "nx2:vi2" && n.kind == static_cast<u8>(Service::CreationKind::IpcCommand) &&
            n.request.is_tipc != 0 &&
            (n.request.command_id == 31 || n.request.command_id == 32)) {
            vi2_sessions.insert(n.parent_node_id);
        }
        if (n.kind == static_cast<u8>(Service::CreationKind::IpcCommand) &&
            n.request.is_tipc != 0 && n.request.command_id == 204 &&
            n.name.starts_with("nx2:gsv")) {
            ++gsv_syncpt_events;
        }
        if (n.kind == static_cast<u8>(Service::CreationKind::IpcCommand) &&
            n.request.is_tipc != 0 && n.request.command_id == 3 &&
            (n.name == "nx2:vdec" || n.name == "nx2:vdec2" || n.name == "nx2:vdecsvc")) {
            ++vdec_events;
        }

        if (n.kind == static_cast<u8>(Service::CreationKind::IpcCommand)) {
            const auto parent_it = node_by_id.find(n.parent_node_id);
            if (n.parent_node_id == 0 || parent_it == node_by_id.end()) {
                LOG_ERROR(Core,
                          "Save state: SVCI creation node {} references missing or forward parent "
                          "{}",
                          n.node_id, n.parent_node_id);
                return Result::LayoutMismatch;
            }
            if (n.parent_setup_count > parent_it->second->setup_commands.size()) {
                LOG_ERROR(Core,
                          "Save state: SVCI creation node {} requires {} setup commands from "
                          "parent {}, only {} recorded",
                          n.node_id, n.parent_setup_count, n.parent_node_id,
                          parent_it->second->setup_commands.size());
                return Result::LayoutMismatch;
            }
            if (n.request.has_unsupported_input != 0 || n.request.cmd_buf.empty()) {
                LOG_ERROR(Core,
                          "Save state: SVCI creation node {} ({} cmd {}) has unsupported IPC "
                          "inputs (cannot replay safely)",
                          n.node_id, n.name, n.request.command_id);
                return Result::Unsupported;
            }
            if (!RequestEncodesCommand(n.request)) {
                LOG_ERROR(Core,
                          "Save state: SVCI creation node {} ({} cmd {}) has a command buffer that "
                          "doesn't encode that command",
                          n.node_id, parent_it->second->name, n.request.command_id);
                return Result::Corrupt;
            }
            if (parent_it->second->kind != static_cast<u8>(Service::CreationKind::SmStubService) &&
                !Service::IsReplayableCreationCommand(parent_it->second->name, n.request.command_id,
                                                      n.request.is_tipc != 0)) {
                LOG_ERROR(Core,
                          "Save state: SVCI creation node {} comes from {} cmd {}, which load "
                          "doesn't replay",
                          n.node_id, parent_it->second->name, n.request.command_id);
                return Result::Unsupported;
            }
            if (parent_it->second->name == "fsp-srv" &&
                (n.request.command_id == 51 || n.request.command_id == 53)) {
                if (!SaveOpenIsInScope(system, *process, n.request)) {
                    LOG_ERROR(Core,
                              "Save state: SVCI creation node {} opens save data that isn't this "
                              "program's existing user save",
                              n.node_id);
                    return Result::Unsupported;
                }
            }
            if (n.result_kind < static_cast<u8>(Service::IpcResultKind::DomainObject) ||
                n.result_kind > static_cast<u8>(Service::IpcResultKind::MoveEvent)) {
                LOG_ERROR(Core, "Save state: SVCI node {} has unknown result_kind {}", n.node_id,
                          n.result_kind);
                return Result::Corrupt;
            }
            if (n.result_kind == static_cast<u8>(Service::IpcResultKind::MoveSession) ||
                n.result_kind == static_cast<u8>(Service::IpcResultKind::CopySession)) {
                ++needed_sessions;
            }
        } else if (n.kind == static_cast<u8>(Service::CreationKind::NamedPort) ||
                   n.kind == static_cast<u8>(Service::CreationKind::SmService)) {
            Kernel::KScopedAutoObject<Kernel::KClientPort> port{kernel, nullptr};
            if (!TryFindNamedPortOrService(system, kernel, n.kind, n.name, true, port)) {
                LOG_ERROR(Core,
                          "Save state: SVCI could not find service/port '{}' on fresh boot",
                          n.name);
                return Result::LayoutMismatch;
            }
            ++needed_sessions;
        } else if (n.kind == static_cast<u8>(Service::CreationKind::SmStubService)) {
            Kernel::KScopedAutoObject<Kernel::KClientPort> sm_port{kernel, nullptr};
            if (!TryFindNamedPortOrService(system, kernel,
                                           static_cast<u8>(Service::CreationKind::NamedPort), "sm:",
                                           true, sm_port) ||
                sm_port->GetParent() == nullptr ||
                kernel.FindServerManagerForPort(&sm_port->GetParent()->GetServerPort()) ==
                    nullptr) {
                LOG_ERROR(Core,
                          "Save state: SVCI sm: ServerManager unavailable for stub service '{}'",
                          n.name);
                return Result::LayoutMismatch;
            }
            ++needed_sessions;
        } else {
            LOG_ERROR(Core, "Save state: SVCI node {} has unknown CreationKind {}", n.node_id,
                      n.kind);
            return Result::Corrupt;
        }

        const std::string handler_name =
            n.kind == static_cast<u8>(Service::CreationKind::SmStubService)
                ? fmt::format("{}{}", Service::Nx2StubPrefix, n.name)
                : n.name;
        for (const auto& sc : n.setup_commands) {
            if (sc.has_unsupported_input != 0 || sc.cmd_buf.empty()) {
                LOG_ERROR(Core,
                          "Save state: SVCI node {} setup command {} has unsupported IPC inputs",
                          n.node_id, sc.command_id);
                return Result::Unsupported;
            }
            if (!RequestEncodesCommand(sc)) {
                LOG_ERROR(Core,
                          "Save state: SVCI node {} ({}) setup command {} has a command buffer "
                          "that doesn't encode that command",
                          n.node_id, handler_name, sc.command_id);
                return Result::Corrupt;
            }
            if (!Service::IsSetupCommandForTracking(handler_name, sc.command_id, sc.is_tipc != 0)) {
                LOG_ERROR(Core,
                          "Save state: SVCI node {} ({}) has setup command {}, which load doesn't "
                          "replay",
                          n.node_id, handler_name, sc.command_id);
                return Result::Unsupported;
            }
        }
    }

    std::unordered_map<u32, ValidatedHandleInfo> validated_handles;
    std::unordered_set<u16> seen_indices;
    const auto table_size = handle_table.GetTableSize();

    auto register_validated_handle = [&](u32 handle, u16 token, const std::string& type_name) {
        if (handle == 0 || Kernel::Svc::IsPseudoHandle(handle)) {
            LOG_ERROR(Core, "Save state: SVCI contains invalid/pseudo handle {:#x}", handle);
            return false;
        }
        const auto bits = DecodeHandleBits(handle);
        if (bits.reserved != 0 || bits.linear_id == 0 || bits.index >= table_size) {
            LOG_ERROR(Core, "Save state: SVCI handle {:#x} out of bounds or invalid encoding",
                      handle);
            return false;
        }
        if (!seen_indices.insert(bits.index).second) {
            LOG_ERROR(Core, "Save state: SVCI has duplicate handle slot index {} ({:#x})",
                      bits.index, handle);
            return false;
        }
        Kernel::Handle live_handle = 0;
        if (auto live_obj = handle_table.GetObjectByIndex(kernel, &live_handle, bits.index);
            live_obj.IsNotNull()) {
            LOG_ERROR(Core,
                      "Save state: SVCI handle {:#x} (slot {}) collides with live handle {:#x} "
                      "({})",
                      handle, bits.index, live_handle, live_obj->GetTypeObj().GetName());
            return false;
        }
        validated_handles.emplace(handle, ValidatedHandleInfo{token, type_name});
        return true;
    };

    const auto is_session_node = [](const SavedCreationNode* node) {
        if (node == nullptr) {
            return false;
        }
        const auto kind = static_cast<Service::CreationKind>(node->kind);
        if (kind == Service::CreationKind::NamedPort ||
            kind == Service::CreationKind::SmService ||
            kind == Service::CreationKind::SmStubService) {
            return true;
        }
        if (kind != Service::CreationKind::IpcCommand) {
            return false;
        }
        const auto rk = static_cast<Service::IpcResultKind>(node->result_kind);
        return rk == Service::IpcResultKind::MoveSession ||
               rk == Service::IpcResultKind::CopySession;
    };
    std::unordered_map<u32, const SessionEntry*> session_entry_by_handle;
    session_entry_by_handle.reserve(snapshot.sessions.size());
    for (const auto& s : snapshot.sessions) {
        session_entry_by_handle.emplace(s.handle, &s);
    }
    std::unordered_map<u32, ValidatedSessionBinding> validated_sessions;

    for (const auto& g : snapshot.session_groups) {
        if (g.root_node_id == 0 || !node_by_id.contains(g.root_node_id)) {
            LOG_ERROR(Core, "Save state: SVCI session group {} missing root node {}", g.group_id,
                      g.root_node_id);
            return Result::LayoutMismatch;
        }
        if (!is_session_node(node_by_id[g.root_node_id])) {
            LOG_ERROR(Core,
                      "Save state: SVCI session group {} root node {} does not produce a session",
                      g.group_id, g.root_node_id);
            return Result::LayoutMismatch;
        }
        u32 primary_instance_id = 0;
        for (const auto& sh : g.handles) {
            if (sh.is_primary != 0) {
                primary_instance_id = sh.session_instance_id;
                break;
            }
        }
        std::unordered_set<u32> cloned_instances;
        for (const auto& sh : g.handles) {
            if (sh.node_id != 0 && !node_by_id.contains(sh.node_id)) {
                LOG_ERROR(Core, "Save state: SVCI handle {:#x} references missing node {}",
                          sh.handle, sh.node_id);
                return Result::LayoutMismatch;
            }
            if (sh.node_id != 0 && !is_session_node(node_by_id[sh.node_id])) {
                LOG_ERROR(Core,
                          "Save state: SVCI session handle {:#x} references node {} that does not "
                          "produce a session",
                          sh.handle, sh.node_id);
                return Result::LayoutMismatch;
            }
            if (sh.is_primary == 0 && sh.session_instance_id != primary_instance_id &&
                cloned_instances.insert(sh.session_instance_id).second) {
                ++needed_sessions;
            }
            if (!register_validated_handle(sh.handle, kclient_session_token, "KClientSession")) {
                return Result::LayoutMismatch;
            }
        }
        constexpr u32 MaxDomainHandlers = 65536;
        if (g.domain_handler_count > MaxDomainHandlers) {
            LOG_ERROR(Core,
                      "Save state: SVCI session group {} domain_handler_count {} exceeds limit {}",
                      g.group_id, g.domain_handler_count, MaxDomainHandlers);
            return Result::Corrupt;
        }
        std::unordered_map<u32, std::string> domain_handlers;
        for (const auto& d : g.domain_objects) {
            if (d.object_id == 0 || d.object_id > g.domain_handler_count) {
                LOG_ERROR(Core,
                          "Save state: SVCI domain object {} out of bounds (count {}) for group {}",
                          d.object_id, g.domain_handler_count, g.group_id);
                return Result::Corrupt;
            }
            if (!node_by_id.contains(d.node_id)) {
                LOG_ERROR(Core,
                          "Save state: SVCI domain object {} (node {}) out of bounds for group {}",
                          d.object_id, d.node_id, g.group_id);
                return Result::LayoutMismatch;
            }
            if (const auto* dnode = node_by_id[d.node_id];
                !is_session_node(dnode) &&
                !(dnode->kind == static_cast<u8>(Service::CreationKind::IpcCommand) &&
                  dnode->result_kind == static_cast<u8>(Service::IpcResultKind::DomainObject))) {
                LOG_ERROR(Core,
                          "Save state: SVCI domain object {} (node {}) does not produce a handler "
                          "for group {}",
                          d.object_id, d.node_id, g.group_id);
                return Result::LayoutMismatch;
            }
            if (g.is_domain != 0 &&
                !domain_handlers.emplace(d.object_id, d.handler_name).second) {
                LOG_ERROR(Core, "Save state: SVCI domain object {} is repeated for group {}",
                          d.object_id, g.group_id);
                return Result::Corrupt;
            }
        }
        for (const auto& sh : g.handles) {
            ValidatedSessionBinding binding{};
            binding.is_domain = g.is_domain != 0;
            if (binding.is_domain) {
                binding.domain_handlers = domain_handlers;
            } else if (const auto it = session_entry_by_handle.find(sh.handle);
                       it != session_entry_by_handle.end() && it->second->is_domain == 0) {
                binding.session_handler_name = it->second->handler_name;
            }
            validated_sessions.emplace(sh.handle, std::move(binding));
        }
    }

    for (const auto& o : snapshot.kernel_objects) {
        if ((o.class_token != kreadable_token && o.class_token != kshmem_token &&
             o.class_token != kevent_token) ||
            o.node_id == 0 || !node_by_id.contains(o.node_id)) {
            LOG_ERROR(Core,
                      "Save state: SVCI kernel object handle {:#x} ({}) has missing node {}",
                      o.handle, o.type_name, o.node_id);
            return Result::LayoutMismatch;
        }
        const auto* node = node_by_id[o.node_id];
        const auto kind = static_cast<Service::IpcResultKind>(node->result_kind);
        const bool kind_matches =
            node->kind == static_cast<u8>(Service::CreationKind::IpcCommand) &&
            (o.class_token == kreadable_token
                 ? (kind == Service::IpcResultKind::CopyReadableEvent ||
                    kind == Service::IpcResultKind::MoveReadableEvent)
             : o.class_token == kshmem_token
                 ? (kind == Service::IpcResultKind::CopySharedMemory ||
                    kind == Service::IpcResultKind::MoveSharedMemory)
                 : (kind == Service::IpcResultKind::CopyEvent ||
                    kind == Service::IpcResultKind::MoveEvent));
        if (!kind_matches) {
            LOG_ERROR(Core,
                      "Save state: SVCI kernel object handle {:#x} ({}) points to node {} that "
                      "creates a different kind of object ({})",
                      o.handle, o.type_name, o.node_id, node->result_kind);
            return Result::LayoutMismatch;
        }
        if (!register_validated_handle(o.handle, o.class_token, o.type_name)) {
            return Result::LayoutMismatch;
        }
    }

    for (const auto& eg : snapshot.event_groups) {
        for (const auto& eh : eg.handles) {
            const u16 expected_token = eh.is_event != 0 ? kevent_token : kreadable_token;
            if (!register_validated_handle(eh.handle, expected_token, eh.type_name)) {
                return Result::LayoutMismatch;
            }
        }
    }

    if (handle_table.GetCount() + validated_handles.size() > table_size) {
        LOG_ERROR(Core,
                  "Save state: SVCI requires {} handle slots, exceeds table capacity {}",
                  validated_handles.size(), table_size - handle_table.GetCount());
        return Result::LayoutMismatch;
    }

    if (const auto* rlimit = process->GetResourceLimit()) {
        const s64 free_sessions = rlimit->GetFreeValue(Kernel::LimitableResource::SessionCountMax);
        const s64 free_events = rlimit->GetFreeValue(Kernel::LimitableResource::EventCountMax);
        if (free_sessions < static_cast<s64>(needed_sessions)) {
            LOG_ERROR(Core, "Save state: SVCI needs {} sessions, only {} free in resource limit",
                      needed_sessions, free_sessions);
            return Result::LayoutMismatch;
        }
        if (free_events < static_cast<s64>(snapshot.event_groups.size())) {
            LOG_ERROR(Core, "Save state: SVCI needs {} events, only {} free in resource limit",
                      snapshot.event_groups.size(), free_events);
            return Result::LayoutMismatch;
        }
    }

    auto& page_table = process->GetPageTable();
    for (const auto& m : snapshot.shared_mappings) {
        if (m.node_id == 0 || !node_by_id.contains(m.node_id)) {
            LOG_ERROR(Core,
                      "Save state: SVCI shared mapping [{:#x}, {:#x}) missing CreationNode",
                      m.address, m.address + m.size);
            return Result::LayoutMismatch;
        }
        const auto* node = node_by_id[m.node_id];
        if (node->kind != static_cast<u8>(Service::CreationKind::IpcCommand) ||
            (node->result_kind != static_cast<u8>(Service::IpcResultKind::CopySharedMemory) &&
             node->result_kind != static_cast<u8>(Service::IpcResultKind::MoveSharedMemory))) {
            LOG_ERROR(Core,
                      "Save state: SVCI shared mapping [{:#x}, {:#x}) points to non-shmem node {}",
                      m.address, m.address + m.size, m.node_id);
            return Result::LayoutMismatch;
        }
        const auto perm = static_cast<Kernel::Svc::MemoryPermission>(m.permission);
        if ((perm != Kernel::Svc::MemoryPermission::Read &&
             perm != Kernel::Svc::MemoryPermission::ReadWrite) ||
            !page_table.CanContain(m.address, m.size, Kernel::KMemoryState::Shared)) {
            LOG_ERROR(Core,
                      "Save state: SVCI shared mapping [{:#x}, {:#x}) invalid region or perm {:#x}",
                      m.address, m.address + m.size, m.permission);
            return Result::LayoutMismatch;
        }
    }

    const auto pending_shared = PageTableState::GetPendingSharedBlocks();
    for (const auto& blk : pending_shared) {
        const bool matched = std::any_of(
            snapshot.shared_mappings.begin(), snapshot.shared_mappings.end(),
            [&](const SavedSharedMappingEntry& m) {
                return m.address == blk.address && m.size == blk.size &&
                       m.permission == static_cast<u32>(blk.permission);
            });
        if (!matched) {
            LOG_ERROR(Core,
                      "Save state: PMAP deferred Shared block [{:#x}, {:#x}) perm={} has no "
                      "matching SVCI SharedMemory mapping",
                      blk.address, blk.address + blk.size, static_cast<u32>(blk.permission));
            return Result::LayoutMismatch;
        }
    }

    for (const auto& c : snapshot.counts) {
        if (c.class_token != kthread_token && c.class_token != kclient_session_token &&
            c.class_token != kevent_token && c.class_token != kreadable_token &&
            c.class_token != kshmem_token) {
            LOG_ERROR(Core, "Save state: SVCI refuses unsupported handle type {} (count={})",
                      c.type_name, c.count);
            return Result::Unsupported;
        }
    }

    {
        std::scoped_lock lk{g_validated_mutex};
        g_validated = ValidatedState{
            .handles = std::move(validated_handles),
            .sessions = std::move(validated_sessions),
            .audio_out_events = audio_out_events,
            .audsmx_events = audsmx_events,
            .nx2_vi2_events = static_cast<u32>(vi2_sessions.size()),
            .gsv_syncpt_events = gsv_syncpt_events,
            .vdec_events = vdec_events,
        };
    }

    return Result::Success;
}

struct RebuiltNodeState {
    Service::SessionRequestHandlerPtr handler;
    std::shared_ptr<Service::SessionRequestManager> session_mgr;
    Kernel::KServerSession* server_session = nullptr;
    Kernel::KAutoObject* object = nullptr;
    u32 setup_applied = 0;
    bool owns_move_ref = false;
};

Result ReplayOneCommand(Core::System& system, Kernel::KProcess* process,
                        Kernel::KThread* cur_thread, RebuiltNodeState& target_state,
                        const SavedIpcRequest& sreq, Service::HLERequestContext& ctx,
                        bool is_setup) {
    if (!target_state.handler || !target_state.session_mgr) {
        LOG_ERROR(Core, "Save state: SVCI replay target missing handler or manager");
        return Result::LayoutMismatch;
    }
    {
        const std::string_view rebuilt_name{target_state.handler->HandlerName()};
        const bool allowed =
            is_setup ? Service::IsSetupCommandForTracking(rebuilt_name, sreq.command_id,
                                                          sreq.is_tipc != 0)
                     : Service::IsReplayableCreationCommand(rebuilt_name, sreq.command_id,
                                                            sreq.is_tipc != 0);
        if (!allowed) {
            LOG_ERROR(Core, "Save state: SVCI replay of cmd {} is not allowed on rebuilt handler {}",
                      sreq.command_id, rebuilt_name);
            return Result::Unsupported;
        }
    }

    auto& kernel = system.Kernel();
    if (sreq.is_domain_request != 0 && !target_state.session_mgr->IsDomain()) {
        target_state.session_mgr->ConvertToDomain();
    }

    const Service::CapturedIpcRequest req = ToRuntimeRequest(sreq);
    ctx.SetSessionRequestManager(target_state.session_mgr);
    ctx.EnableReplay(req.buffer_x, req.buffer_a, req.is_domain_request);

    std::array<u32, IPC::COMMAND_BUFFER_LENGTH> cmd_words{};
    const std::size_t nwords = std::min(req.cmd_buf.size(), cmd_words.size());
    if (nwords > 0) {
        std::copy_n(req.cmd_buf.data(), nwords, cmd_words.data());
    }

    std::vector<Kernel::Handle> temp_handles;
    SCOPE_EXIT {
        for (const Kernel::Handle h : temp_handles) {
            process->GetHandleTable().Remove(kernel, h);
        }
    };
    if (!req.transfer_memory.empty()) {
        const auto* header = reinterpret_cast<const IPC::CommandHeader*>(cmd_words.data());
        if (!header->enable_handle_descriptor) {
            return Result::Corrupt;
        }
        const auto* hdesc = reinterpret_cast<const IPC::HandleDescriptorHeader*>(&cmd_words[2]);
        const std::size_t first_copy = 3 + (hdesc->send_current_pid ? 2 : 0);
        for (const auto& t : req.transfer_memory) {
            const std::size_t word = first_copy + t.copy_index;
            if (t.copy_index >= hdesc->num_handles_to_copy || word >= cmd_words.size()) {
                return Result::Corrupt;
            }
            Kernel::KScopedResourceReservation reservation(
                kernel, process, Kernel::LimitableResource::TransferMemoryCountMax);
            if (!reservation.Succeeded()) {
                return Result::LayoutMismatch;
            }
            auto* tm = Kernel::KTransferMemory::Create(kernel);
            if (tm == nullptr) {
                return Result::LayoutMismatch;
            }
            SCOPE_EXIT {
                tm->Close(kernel);
            };
            if (const ::Result r = tm->Initialize(kernel, t.address, t.size,
                                                  static_cast<Kernel::Svc::MemoryPermission>(
                                                      t.permission));
                r.IsError()) {
                LOG_ERROR(Core,
                          "Save state: SVCI cannot recreate transfer memory [{:#x}, +{:#x}) for "
                          "cmd {}: {:#x}",
                          t.address, t.size, req.command_id, r.raw);
                return Result::LayoutMismatch;
            }
            reservation.Commit();
            Kernel::KTransferMemory::Register(kernel, tm);
            Kernel::Handle h{};
            if (process->GetHandleTable().Add(kernel, std::addressof(h), tm).IsError()) {
                return Result::LayoutMismatch;
            }
            temp_handles.push_back(h);
            cmd_words[word] = h;
        }
    }

    if (const ::Result parse_res =
            ctx.PopulateFromIncomingCommandBuffer(reinterpret_cast<u32_le*>(cmd_words.data()));
        parse_res.IsError()) {
        LOG_ERROR(Core, "Save state: SVCI failed to parse replayed IPC cmd {}: {:#x}",
                  req.command_id, parse_res.raw);
        return Core::SaveState::Result::Corrupt;
    }
    if (ctx.IsTipc() != (req.is_tipc != 0) || ctx.GetCommand() != req.command_id) {
        LOG_ERROR(Core, "Save state: SVCI replayed IPC cmd {} parsed as cmd {}", req.command_id,
                  ctx.GetCommand());
        return Core::SaveState::Result::Corrupt;
    }

    const auto state_before = cur_thread->GetState();
    const ::Result res = target_state.handler->HandleSyncRequest(*target_state.server_session, ctx);
    if (cur_thread->GetState() != state_before) {
        LOG_WARNING(Core,
                    "Save state: SVCI replayed IPC {}::{} changed the main thread's state {} -> {} "
                    "(wait reason {})",
                    target_state.handler->HandlerName(), req.command_id,
                    static_cast<u32>(state_before), static_cast<u32>(cur_thread->GetState()),
                    static_cast<u32>(cur_thread->GetWaitReasonForDebugging()));
    }
    if (res.IsError()) {
        LOG_ERROR(Core, "Save state: SVCI replayed IPC {}::{} returned kernel error {:#x}",
                  target_state.handler->HandlerName(), req.command_id, res.raw);
        return Result::LayoutMismatch;
    }

    const u32 data_offset = ctx.GetDataPayloadOffset();
    if (data_offset < IPC::COMMAND_BUFFER_LENGTH &&
        ctx.CommandBuffer()[data_offset] != ResultSuccess.raw) {
        LOG_ERROR(Core, "Save state: SVCI replayed IPC {}::{} returned service result {:#x}",
                  target_state.handler->HandlerName(), req.command_id,
                  ctx.CommandBuffer()[data_offset]);
        return Result::LayoutMismatch;
    }

    (void)kernel;
    (void)process;
    (void)cur_thread;
    return Result::Success;
}

Result ApplySnapshot(Core::System& system, const ServiceInventorySnapshot& snapshot) {
    auto* process = system.ApplicationProcess();
    if (process == nullptr || process->GetThreadList().empty()) {
        return Result::NoApplication;
    }
    auto& kernel = system.Kernel();
    auto& handle_table = process->GetHandleTable();

    Kernel::KThread* const app_thread = &process->GetThreadList().front();
    Kernel::KThread* const prev_emu_thread = kernel.GetCurrentEmuThread();
    kernel.SetCurrentEmuThread(app_thread);
    SCOPE_EXIT {
        kernel.SetCurrentEmuThread(prev_emu_thread);
    };

    process->SetPointerBufferSize(snapshot.pointer_buffer_size);

    std::unordered_map<u32, const SavedCreationNode*> node_by_id;
    std::unordered_map<u32, std::shared_ptr<const Service::CreationNode>> runtime_nodes;
    std::unordered_map<u32, RebuiltNodeState> states;
    std::vector<Kernel::KAutoObject*> unconsumed_move_objects;
    SCOPE_EXIT {
        for (auto& [id, st] : states) {
            if (st.owns_move_ref && st.object != nullptr) {
                st.object->Close(kernel);
            }
        }
        for (auto* obj : unconsumed_move_objects) {
            if (obj != nullptr) {
                obj->Close(kernel);
            }
        }
    };

    for (const auto& n : snapshot.creation_nodes) {
        node_by_id.emplace(n.node_id, &n);
        std::shared_ptr<const Service::CreationNode> parent;
        if (n.parent_node_id != 0) {
            parent = runtime_nodes[n.parent_node_id];
        }
        Service::CapturedIpcRequest req =
            n.kind == static_cast<u8>(Service::CreationKind::IpcCommand)
                ? ToRuntimeRequest(n.request)
                : Service::CapturedIpcRequest{};
        auto node = Service::MakeCreationNode(
            static_cast<Service::CreationKind>(n.kind), n.name, std::move(parent), std::move(req),
            static_cast<Service::IpcResultKind>(n.result_kind), n.result_index,
            n.parent_setup_count);
        if (!n.setup_commands.empty()) {
            node->setup_log = std::make_shared<Service::CreationNode::SetupCommandLog>();
            node->setup_log->commands.reserve(n.setup_commands.size());
            for (const auto& sc : n.setup_commands) {
                node->setup_log->commands.push_back(ToRuntimeRequest(sc));
            }
        }
        runtime_nodes.emplace(n.node_id, std::move(node));
    }

    auto ensure_setup_up_to = [&](u32 node_id, u32 target_count) -> Result {
        const auto node_it = node_by_id.find(node_id);
        auto& st = states[node_id];
        const auto& setups = node_it->second->setup_commands;
        if (target_count > setups.size()) {
            return Result::LayoutMismatch;
        }
        while (st.setup_applied < target_count) {
            Service::HLERequestContext ctx{kernel, process->GetMemory(), st.server_session,
                                          app_thread};
            if (const Result r = ReplayOneCommand(system, process, app_thread, st,
                                                  setups[st.setup_applied], ctx, true);
                r != Result::Success) {
                return r;
            }
            for (auto* mv : ctx.OutgoingMoveObjects()) {
                if (mv != nullptr) {
                    unconsumed_move_objects.push_back(mv);
                }
            }
            ++st.setup_applied;
        }
        return Result::Success;
    };

    auto wait_for_session_manager =
        [&](Kernel::KClientPort* client_port,
            Kernel::KServerSession* server_session) -> std::shared_ptr<Service::SessionRequestManager> {
        if (const auto* port_parent = client_port->GetParent()) {
            if (auto* smgr = kernel.FindServerManagerForPort(&port_parent->GetServerPort())) {
                smgr->TryAcceptSessionForPort(&port_parent->GetServerPort());
            }
        }
        constexpr auto kTimeout = std::chrono::milliseconds(5000);
        const auto deadline = std::chrono::steady_clock::now() + kTimeout;
        while (true) {
            if (auto mgr = kernel.FindSessionRequestManager(server_session)) {
                return mgr;
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                return nullptr;
            }
            YieldForServices(system);
        }
    };

    struct CachedReplay {
        u32 node_id;
        u32 parent_node_id;
        u32 setup_count;
        std::vector<u32> cmd_buf;
        std::vector<Kernel::KAutoObject*> copy_objs;
        std::vector<std::shared_ptr<Service::SessionRequestHandler>> dom_objs;
        std::set<u16> taken;
    };
    std::optional<CachedReplay> last_replay;
    std::vector<const SavedCreationNode*> order;
    {
        std::unordered_map<u32, std::vector<const SavedCreationNode*>> children;
        std::vector<const SavedCreationNode*> roots;
        for (const auto& n : snapshot.creation_nodes) {
            if (n.parent_node_id == 0) {
                roots.push_back(&n);
            } else {
                children[n.parent_node_id].push_back(&n);
            }
        }
        for (auto& [parent, list] : children) {
            std::ranges::stable_sort(list, {}, &SavedCreationNode::parent_setup_count);
        }
        std::vector<const SavedCreationNode*> stack(roots.rbegin(), roots.rend());
        while (!stack.empty()) {
            const auto* node = stack.back();
            stack.pop_back();
            order.push_back(node);
            if (const auto it = children.find(node->node_id); it != children.end()) {
                stack.insert(stack.end(), it->second.rbegin(), it->second.rend());
            }
        }
        if (order.size() != snapshot.creation_nodes.size()) {
            LOG_ERROR(Core, "Save state: SVCI creation nodes don't form a tree ({} of {} reached)",
                      order.size(), snapshot.creation_nodes.size());
            return Result::LayoutMismatch;
        }
    }
    for (const auto* node_ptr : order) {
        const auto& n = *node_ptr;
        RebuiltNodeState out_state{};

        if (n.kind == static_cast<u8>(Service::CreationKind::NamedPort) ||
            n.kind == static_cast<u8>(Service::CreationKind::SmService)) {
            Kernel::KScopedAutoObject<Kernel::KClientPort> port{kernel, nullptr};
            if (!TryFindNamedPortOrService(system, kernel, n.kind, n.name, false, port)) {
                LOG_ERROR(Core, "Save state: SVCI lost port '{}' before Apply", n.name);
                return Result::LayoutMismatch;
            }
            Kernel::KClientSession* cs = nullptr;
            if (const ::Result k_res = port->CreateSession(kernel, &cs); k_res.IsError() || !cs) {
                LOG_ERROR(Core, "Save state: SVCI CreateSession('{}') failed: {:#x}", n.name,
                          k_res.raw);
                return Result::LayoutMismatch;
            }
            auto* server_sess = &cs->GetParent()->GetServerSession();
            auto mgr = wait_for_session_manager(port.GetPointerUnsafe(), server_sess);
            if (!mgr) {
                cs->Close(kernel);
                LOG_ERROR(Core,
                          "Save state: SVCI timed out waiting for ServerManager on '{}'",
                          n.name);
                return Result::LayoutMismatch;
            }
            out_state.session_mgr = std::move(mgr);
            out_state.handler = out_state.session_mgr->SessionHandlerPtr();
            out_state.server_session = server_sess;
            out_state.object = cs;
            out_state.owns_move_ref = true;
        } else if (n.kind == static_cast<u8>(Service::CreationKind::SmStubService)) {
            Kernel::KScopedAutoObject<Kernel::KClientPort> sm_port{kernel, nullptr};
            if (!TryFindNamedPortOrService(system, kernel,
                                           static_cast<u8>(Service::CreationKind::NamedPort), "sm:",
                                           false, sm_port) ||
                sm_port->GetParent() == nullptr) {
                return Result::LayoutMismatch;
            }
            auto* smgr = kernel.FindServerManagerForPort(&sm_port->GetParent()->GetServerPort());
            if (smgr == nullptr) {
                return Result::LayoutMismatch;
            }
            Kernel::KScopedResourceReservation session_reservation(
                kernel, process, Kernel::LimitableResource::SessionCountMax);
            if (!session_reservation.Succeeded()) {
                return Result::LayoutMismatch;
            }
            auto* session = Kernel::KSession::Create(kernel);
            if (session == nullptr) {
                return Result::LayoutMismatch;
            }
            session->Initialize(kernel, nullptr, 0);
            session_reservation.Commit();
            Kernel::KSession::Register(kernel, session);

            auto mgr = std::make_shared<Service::SessionRequestManager>(kernel, *smgr);
            mgr->SetRootCreationNode(
                Service::MakeCreationNode(Service::CreationKind::SmStubService, n.name));
            if (n.name == "stpl:u") {
                mgr->SetSessionHandler(std::make_shared<Service::INx2StreamPlayService>(system));
            } else {
                mgr->SetSessionHandler(std::make_shared<Service::INx2StubInterface>(
                    system, Service::INx2StubInterface::InternName(
                                fmt::format("{}{}", Service::Nx2StubPrefix, n.name))));
            }
            smgr->RegisterSession(&session->GetServerSession(), mgr);

            out_state.session_mgr = std::move(mgr);
            out_state.handler = out_state.session_mgr->SessionHandlerPtr();
            out_state.server_session = &session->GetServerSession();
            out_state.object = &session->GetClientSession();
            out_state.owns_move_ref = true;
        } else if (n.kind == static_cast<u8>(Service::CreationKind::IpcCommand)) {
            if (const Result sr = ensure_setup_up_to(n.parent_node_id, n.parent_setup_count);
                sr != Result::Success) {
                return sr;
            }
            auto& parent_st = states[n.parent_node_id];
            const bool reuse = last_replay && last_replay->node_id + 1 == n.node_id &&
                               last_replay->parent_node_id == n.parent_node_id &&
                               last_replay->setup_count == n.parent_setup_count &&
                               last_replay->cmd_buf == n.request.cmd_buf &&
                               !last_replay->taken.contains(n.result_index);
            Service::HLERequestContext ctx{kernel, process->GetMemory(), parent_st.server_session,
                                          app_thread};
            if (!reuse) {
                last_replay.reset();
                if (const Result rr = ReplayOneCommand(system, process, app_thread, parent_st,
                                                       n.request, ctx, false);
                    rr != Result::Success) {
                    return rr;
                }
                const bool moved = std::ranges::any_of(
                    ctx.OutgoingMoveObjects(), [](const auto* object) { return object != nullptr; });
                if (!moved) {
                    last_replay.emplace(CachedReplay{
                        .node_id = n.node_id,
                        .parent_node_id = n.parent_node_id,
                        .setup_count = n.parent_setup_count,
                        .cmd_buf = n.request.cmd_buf,
                        .copy_objs = {ctx.OutgoingCopyObjects().begin(),
                                      ctx.OutgoingCopyObjects().end()},
                        .dom_objs = {ctx.OutgoingDomainObjects().begin(),
                                     ctx.OutgoingDomainObjects().end()},
                        .taken = {},
                    });
                }
            } else {
                last_replay->node_id = n.node_id;
                LOG_INFO(Core,
                         "Save state: SVCI node {} ({} cmd {}) takes result {} from the replay of "
                         "the node before it",
                         n.node_id, n.name, n.request.command_id, n.result_index);
            }
            if (last_replay) {
                last_replay->taken.insert(n.result_index);
            }

            std::vector<Kernel::KAutoObject*> move_objs;
            std::vector<Kernel::KAutoObject*> copy_objs;
            std::vector<std::shared_ptr<Service::SessionRequestHandler>> dom_objs;
            if (reuse) {
                copy_objs = last_replay->copy_objs;
                dom_objs = last_replay->dom_objs;
            } else {
                move_objs.assign(ctx.OutgoingMoveObjects().begin(), ctx.OutgoingMoveObjects().end());
                copy_objs.assign(ctx.OutgoingCopyObjects().begin(), ctx.OutgoingCopyObjects().end());
                dom_objs.assign(ctx.OutgoingDomainObjects().begin(),
                                ctx.OutgoingDomainObjects().end());
            }

            const auto rk = static_cast<Service::IpcResultKind>(n.result_kind);
            if (rk == Service::IpcResultKind::DomainObject) {
                if (n.result_index >= dom_objs.size() || !dom_objs[n.result_index]) {
                    LOG_ERROR(Core, "Save state: SVCI replay node {} missing domain object {}",
                              n.node_id, n.result_index);
                    for (auto* mv : move_objs) {
                        if (mv)
                            unconsumed_move_objects.push_back(mv);
                    }
                    return Result::LayoutMismatch;
                }
                out_state.handler = std::move(dom_objs[n.result_index]);
                out_state.session_mgr = parent_st.session_mgr;
                out_state.server_session = parent_st.server_session;
                for (auto* mv : move_objs) {
                    if (mv)
                        unconsumed_move_objects.push_back(mv);
                }
            } else {
                const bool is_move = (rk == Service::IpcResultKind::MoveSession ||
                                      rk == Service::IpcResultKind::MoveReadableEvent ||
                                      rk == Service::IpcResultKind::MoveSharedMemory ||
                                      rk == Service::IpcResultKind::MoveEvent);
                const auto& vec = is_move ? move_objs : copy_objs;
                if (n.result_index >= vec.size() || vec[n.result_index] == nullptr) {
                    LOG_ERROR(Core, "Save state: SVCI replay node {} missing {} object {}",
                              n.node_id, is_move ? "move" : "copy", n.result_index);
                    for (auto* mv : move_objs) {
                        if (mv)
                            unconsumed_move_objects.push_back(mv);
                    }
                    return Result::LayoutMismatch;
                }
                Kernel::KAutoObject* picked = vec[n.result_index];
                for (std::size_t i = 0; i < move_objs.size(); ++i) {
                    if (move_objs[i] != nullptr && !(is_move && i == n.result_index)) {
                        unconsumed_move_objects.push_back(move_objs[i]);
                    }
                }
                out_state.object = picked;
                out_state.owns_move_ref = is_move;

                if (rk == Service::IpcResultKind::MoveSession ||
                    rk == Service::IpcResultKind::CopySession) {
                    auto* cs = picked->DynamicCast<Kernel::KClientSession*>();
                    if (cs == nullptr || cs->GetParent() == nullptr) {
                        return Result::LayoutMismatch;
                    }
                    out_state.server_session = &cs->GetParent()->GetServerSession();
                    out_state.session_mgr =
                        kernel.FindSessionRequestManager(out_state.server_session);
                    if (!out_state.session_mgr) {
                        return Result::LayoutMismatch;
                    }
                    out_state.handler = out_state.session_mgr->SessionHandlerPtr();
                }
            }
        }

        states.emplace(n.node_id, std::move(out_state));
    }

    std::unordered_map<u32, Kernel::KClientSession*> session_instances;
    for (const auto& n : snapshot.creation_nodes) {
        if (!n.setup_commands.empty() && states.contains(n.node_id) &&
            states[n.node_id].handler != nullptr && states[n.node_id].session_mgr != nullptr) {
            if (const Result sr =
                    ensure_setup_up_to(n.node_id, static_cast<u32>(n.setup_commands.size()));
                sr != Result::Success) {
                return sr;
            }
        }
    }

    for (const auto& g : snapshot.session_groups) {
        auto& root_st = states[g.root_node_id];
        if (!root_st.session_mgr) {
            return Result::LayoutMismatch;
        }
        auto& mgr = root_st.session_mgr;
        if (const auto rnode_it = runtime_nodes.find(g.root_node_id);
            rnode_it != runtime_nodes.end()) {
            mgr->SetRootCreationNode(rnode_it->second);
        }
        if (g.is_initialized_for_sm != 0) {
            mgr->SetIsInitializedForSm();
        }
        if (g.is_domain != 0) {
            if (!mgr->IsDomain()) {
                mgr->ConvertToDomain();
            }
            mgr->ResizeDomainHandlers(g.domain_handler_count);
            for (u32 slot = 0; slot < g.domain_handler_count; ++slot) {
                mgr->CloseDomainHandler(slot);
            }
            for (const auto& d : g.domain_objects) {
                auto& dom_st = states[d.node_id];
                if (!dom_st.handler) {
                    return Result::LayoutMismatch;
                }
                const auto dnode_it = runtime_nodes.find(d.node_id);
                mgr->SetDomainHandler(
                    d.object_id - 1, dom_st.handler,
                    dnode_it != runtime_nodes.end() ? dnode_it->second : nullptr);
                if (d.node_id != g.root_node_id) {
                    mgr->RestoreSetupCommandsFromNode(d.object_id);
                }
            }
        }
        const u32 target_obj_id = g.is_domain != 0 ? 1U : 0U;
        if (mgr->SetupCommandCount(target_obj_id) == 0) {
            mgr->RestoreSetupCommandsFromNode(target_obj_id);
        }

        for (const auto& sh : g.handles) {
            Kernel::KClientSession* cs = nullptr;
            if (const auto inst_it = session_instances.find(sh.session_instance_id);
                inst_it != session_instances.end()) {
                cs = inst_it->second;
            } else if (sh.is_primary != 0 && sh.node_id != 0) {
                auto& src_st = states[sh.node_id];
                cs = src_st.object ? src_st.object->DynamicCast<Kernel::KClientSession*>()
                                   : nullptr;
                if (cs == nullptr) {
                    return Result::LayoutMismatch;
                }
                session_instances.emplace(sh.session_instance_id, cs);
            } else {
                Kernel::KScopedResourceReservation session_reservation(
                    kernel, process, Kernel::LimitableResource::SessionCountMax);
                if (!session_reservation.Succeeded()) {
                    return Result::LayoutMismatch;
                }
                auto* cloned = Kernel::KSession::Create(kernel);
                if (cloned == nullptr) {
                    return Result::LayoutMismatch;
                }
                cloned->Initialize(kernel, nullptr, 0);
                session_reservation.Commit();
                Kernel::KSession::Register(kernel, cloned);
                mgr->GetServerManager().RegisterSession(&cloned->GetServerSession(), mgr);
                cs = &cloned->GetClientSession();
                session_instances.emplace(sh.session_instance_id, cs);
                unconsumed_move_objects.push_back(cs);
            }

            if (const ::Result reg_res = handle_table.RegisterAt(kernel, sh.handle, cs);
                reg_res.IsError()) {
                LOG_ERROR(Core,
                          "Save state: SVCI failed to register session handle {:#x}: {:#x}",
                          sh.handle, reg_res.raw);
                return Result::LayoutMismatch;
            }
        }
    }

    for (const auto& o : snapshot.kernel_objects) {
        auto& st = states[o.node_id];
        if (st.object == nullptr || st.object->GetTypeObj().GetClassToken() != o.class_token) {
            LOG_ERROR(Core, "Save state: SVCI replay for {} handle {:#x} made no object of that type",
                      o.type_name, o.handle);
            return Result::LayoutMismatch;
        }
        if (const auto rnode_it = runtime_nodes.find(o.node_id); rnode_it != runtime_nodes.end()) {
            kernel.SetObjectCreationNode(st.object, rnode_it->second, true);
        }
        if (const ::Result reg_res = handle_table.RegisterAt(kernel, o.handle, st.object);
            reg_res.IsError()) {
            LOG_ERROR(Core,
                      "Save state: SVCI failed to register {} handle {:#x}: {:#x}",
                      o.type_name, o.handle, reg_res.raw);
            return Result::LayoutMismatch;
        }
        if (o.class_token == Kernel::KEvent::GetStaticTypeObj().GetClassToken()) {
            if (auto* ev = st.object->DynamicCast<Kernel::KEvent*>()) {
                if (o.is_signaled != 0) {
                    void(ev->Signal(kernel));
                } else {
                    void(ev->Clear(kernel));
                }
            }
        }
        if (o.class_token == Kernel::KReadableEvent::GetStaticTypeObj().GetClassToken()) {
            if (auto* re = st.object->DynamicCast<Kernel::KReadableEvent*>()) {
                bool now_signaled = false;
                {
                    Kernel::KScopedSchedulerLock lk{kernel};
                    now_signaled = re->IsSignaled(kernel);
                }
                if (now_signaled != (o.is_signaled != 0)) {
                    if (o.is_signaled != 0) {
                        if (auto* parent = re->GetParent()) {
                            parent->Signal(kernel);
                        }
                    } else {
                        void(re->Clear(kernel));
                    }
                    LOG_INFO(Core, "Save state: SVCI event handle {:#x} {} as saved", o.handle,
                             o.is_signaled != 0 ? "signalled" : "cleared");
                }
            }
        }
    }

    for (const auto& eg : snapshot.event_groups) {
        Kernel::KScopedResourceReservation event_reservation(
            kernel, process, Kernel::LimitableResource::EventCountMax);
        if (!event_reservation.Succeeded()) {
            return Result::LayoutMismatch;
        }
        auto* event = Kernel::KEvent::Create(kernel);
        if (event == nullptr) {
            return Result::LayoutMismatch;
        }
        event->Initialize(kernel, process);
        event_reservation.Commit();
        SCOPE_EXIT {
            event->GetReadableEvent().Close(kernel);
            event->Close(kernel);
        };
        Kernel::KEvent::Register(kernel, event);

        for (const auto& eh : eg.handles) {
            Kernel::KAutoObject* obj =
                eh.is_event != 0 ? static_cast<Kernel::KAutoObject*>(event)
                                 : static_cast<Kernel::KAutoObject*>(&event->GetReadableEvent());
            if (const ::Result reg_res = handle_table.RegisterAt(kernel, eh.handle, obj);
                reg_res.IsError()) {
                LOG_ERROR(Core, "Save state: SVCI failed to register {} handle {:#x}: {:#x}",
                          eh.type_name, eh.handle, reg_res.raw);
                return Result::LayoutMismatch;
            }
        }
        if (eg.is_signaled != 0) {
            event->Signal(kernel);
        }
    }

    kernel.SetCurrentEmuThread(prev_emu_thread);
    auto& state_lock = process->GetStateLock();
    const bool hook_holds_state_lock = state_lock.IsLockedByCurrentThread();
    auto add_shared_memory = [&](Kernel::KSharedMemory* shmem, u64 address, u64 size) {
        if (hook_holds_state_lock) {
            state_lock.Unlock();
        }
        const ::Result r = process->AddSharedMemory(kernel, shmem, address, size);
        if (hook_holds_state_lock) {
            state_lock.Lock();
        }
        return r;
    };
    auto remove_shared_memory = [&](Kernel::KSharedMemory* shmem, u64 address, u64 size) {
        if (hook_holds_state_lock) {
            state_lock.Unlock();
        }
        process->RemoveSharedMemory(kernel, shmem, address, size);
        if (hook_holds_state_lock) {
            state_lock.Lock();
        }
    };
    auto& page_table = process->GetPageTable();
    for (const auto& m : snapshot.shared_mappings) {
        Kernel::KMemoryInfo info{};
        Kernel::Svc::PageInfo page_info{};
        if (page_table.QueryInfo(&info, &page_info, m.address).IsSuccess() &&
            (static_cast<u32>(info.GetState()) & static_cast<u32>(Kernel::KMemoryState::Mask)) ==
                static_cast<u32>(Kernel::Svc::MemoryState::Shared) &&
            info.GetAddress() == m.address && info.GetSize() == m.size) {
            const auto live_perm = ToSvcSharedPermission(info.GetPermission());
            if (live_perm && static_cast<u32>(*live_perm) == m.permission) {
                continue;
            }
            LOG_ERROR(Core,
                      "Save state: SVCI shared mapping [{:#x}, {:#x}) already mapped with "
                      "permission {:#x}, expected {:#x}",
                      m.address, m.address + m.size, static_cast<u32>(info.GetPermission()),
                      m.permission);
            return Result::LayoutMismatch;
        }

        auto& st = states[m.node_id];
        auto* shmem = st.object ? st.object->DynamicCast<Kernel::KSharedMemory*>() : nullptr;
        if (shmem == nullptr) {
            LOG_ERROR(Core,
                      "Save state: SVCI shared mapping [{:#x}, {:#x}) could not resolve KSharedMemory",
                      m.address, m.address + m.size);
            return Result::LayoutMismatch;
        }
        if (const auto rnode_it = runtime_nodes.find(m.node_id); rnode_it != runtime_nodes.end()) {
            kernel.SetObjectCreationNode(shmem, rnode_it->second, true);
        }
        if (const ::Result add_res =
                add_shared_memory(shmem, m.address, m.size);
            add_res.IsError()) {
            LOG_ERROR(Core,
                      "Save state: SVCI AddSharedMemory([{:#x}, {:#x})) failed: {:#x}",
                      m.address, m.address + m.size, add_res.raw);
            return Core::SaveState::Result::LayoutMismatch;
        }
        const auto perm = static_cast<Kernel::Svc::MemoryPermission>(m.permission);
        if (const ::Result map_res = shmem->Map(*process, m.address, m.size, perm);
            map_res.IsError()) {
            remove_shared_memory(shmem, m.address, m.size);
            LOG_ERROR(Core,
                      "Save state: SVCI KSharedMemory::Map([{:#x}, {:#x})) failed: {:#x}",
                      m.address, m.address + m.size, map_res.raw);
            return Result::LayoutMismatch;
        }
    }

    LogAppliedServiceDisposition(snapshot);
    return Result::Success;
}

}

Result Save(Core::System& system, Archive& ar) {
    auto* process = system.ApplicationProcess();
    if (process == nullptr) {
        return Result::NoApplication;
    }

    auto& kernel = system.Kernel();
    const auto& handle_table = process->GetHandleTable();
    const auto kthread_token = Kernel::KThread::GetStaticTypeObj().GetClassToken();
    const auto kclient_session_token = Kernel::KClientSession::GetStaticTypeObj().GetClassToken();
    const auto kevent_token = Kernel::KEvent::GetStaticTypeObj().GetClassToken();
    const auto kreadable_token = Kernel::KReadableEvent::GetStaticTypeObj().GetClassToken();
    const auto kshmem_token = Kernel::KSharedMemory::GetStaticTypeObj().GetClassToken();

    ServiceInventorySnapshot snapshot{};
    snapshot.pointer_buffer_size = process->GetPointerBufferSize();

    std::unordered_map<const Service::CreationNode*, u32> node_ids;
    auto ensure_node = [&](const auto& self,
                           const Service::CreationNode* raw) -> u32 {
        if (raw == nullptr) {
            return 0;
        }
        if (const auto it = node_ids.find(raw); it != node_ids.end()) {
            return it->second;
        }
        const u32 parent_id = self(self, raw->parent.get());
        const u32 new_id = static_cast<u32>(snapshot.creation_nodes.size() + 1);
        node_ids.emplace(raw, new_id);

        SavedCreationNode saved{};
        saved.node_id = new_id;
        saved.kind = static_cast<u8>(raw->kind);
        saved.parent_node_id = parent_id;
        saved.parent_setup_count = raw->parent_setup_count;
        saved.result_kind = static_cast<u8>(raw->result_kind);
        saved.result_index = raw->result_index;
        saved.name = raw->name;
        if (raw->kind == Service::CreationKind::IpcCommand) {
            saved.request = ConvertCapturedRequest(raw->request);
        }
        if (raw->setup_log) {
            std::scoped_lock log_lk{raw->setup_log->mutex};
            saved.setup_commands.reserve(raw->setup_log->commands.size());
            for (const auto& cmd : raw->setup_log->commands) {
                saved.setup_commands.push_back(ConvertCapturedRequest(cmd));
            }
        }
        snapshot.creation_nodes.push_back(std::move(saved));
        return new_id;
    };

    auto attach_setup_commands = [&](u32 node_id, const Service::SessionRequestManager& mgr,
                                     u32 obj_id) {
        if (node_id == 0 || node_id > snapshot.creation_nodes.size()) {
            return;
        }
        auto& saved_cmds = snapshot.creation_nodes[node_id - 1].setup_commands;
        if (!saved_cmds.empty()) {
            return;
        }
        const auto runtime_cmds = mgr.SnapshotSetupCommands(obj_id);
        saved_cmds.reserve(runtime_cmds.size());
        for (const auto& cmd : runtime_cmds) {
            saved_cmds.push_back(ConvertCapturedRequest(cmd));
        }
    };

    struct CountAccum {
        u16 class_token = 0;
        u32 count = 0;
        std::string type_name;
    };
    std::map<u16, CountAccum> count_map;
    std::unordered_map<const Kernel::KAutoObject*, u32> object_instance_ids;
    u32 next_object_instance_id = 1;
    auto get_object_instance_id = [&](const Kernel::KAutoObject* obj) -> u32 {
        auto [it, inserted] = object_instance_ids.emplace(obj, next_object_instance_id);
        if (inserted) {
            ++next_object_instance_id;
        }
        return it->second;
    };

    std::unordered_map<const Service::SessionRequestManager*, std::size_t> group_by_mgr;
    std::unordered_map<const Kernel::KEvent*, std::size_t> group_by_event;
    auto read_signaled = [&](const Kernel::KReadableEvent* re) -> u8 {
        Kernel::KScopedSchedulerLock lk{kernel};
        return re->IsSignaled(kernel) ? u8{1} : u8{0};
    };

    const std::size_t table_size = handle_table.GetTableSize();
    for (std::size_t i = 0; i < table_size; ++i) {
        Kernel::Handle handle = 0;
        auto obj = handle_table.GetObjectByIndex(kernel, &handle, i);
        if (obj.IsNull()) {
            continue;
        }

        const auto& type_obj = obj->GetTypeObj();
        const u16 token = type_obj.GetClassToken();
        auto& acc = count_map[token];
        acc.class_token = token;
        if (acc.type_name.empty()) {
            acc.type_name = type_obj.GetName();
        }
        ++acc.count;

        if (token == kthread_token) {
            continue;
        }

        if (IsSessionLikeToken(token)) {
            SessionEntry entry{};
            TryInspectSessionLike(system, obj.GetPointerUnsafe(), handle, entry);
            snapshot.sessions.push_back(std::move(entry));

            if (token != kclient_session_token) {
                snapshot.unsupported_entries.push_back(fmt::format(
                    "handle {:#x}: {} is not a supported client session", handle,
                    type_obj.GetName()));
                continue;
            }

            auto* cs = obj->DynamicCast<Kernel::KClientSession*>();
            const auto* parent = cs != nullptr ? cs->GetParent() : nullptr;
            if (parent == nullptr || parent->IsClientClosed() || parent->IsServerClosed()) {
                snapshot.unsupported_entries.push_back(
                    fmt::format("handle {:#x}: KClientSession is closed", handle));
                continue;
            }
            auto mgr = kernel.FindSessionRequestManager(&parent->GetServerSession());
            if (!mgr) {
                snapshot.unsupported_entries.push_back(fmt::format(
                    "handle {:#x}: KClientSession has no HLE SessionRequestManager", handle));
                continue;
            }

            auto root_node = mgr->CreationNodeForObject(0);
            if (!root_node) {
                snapshot.unsupported_entries.push_back(fmt::format(
                    "handle {:#x}: KClientSession '{}' has no CreationNode", handle,
                    mgr->HasSessionHandler() ? mgr->SessionHandler().HandlerName() : "?"));
                continue;
            }
            const u32 root_node_id = ensure_node(ensure_node, root_node.get());
            attach_setup_commands(root_node_id, *mgr, 0);

            auto [git, g_inserted] =
                group_by_mgr.emplace(mgr.get(), snapshot.session_groups.size());
            if (g_inserted) {
                SavedSessionGroup group{};
                group.group_id = static_cast<u32>(snapshot.session_groups.size() + 1);
                group.root_node_id = root_node_id;
                group.is_domain = mgr->IsDomain() ? 1 : 0;
                group.is_initialized_for_sm = mgr->GetIsInitializedForSm() ? 1 : 0;
                group.domain_handler_count = static_cast<u32>(mgr->DomainHandlerCount());
                if (mgr->IsDomain()) {
                    const std::size_t dom_count = mgr->DomainHandlerCount();
                    for (std::size_t d = 0; d < dom_count; ++d) {
                        auto dom_handler = mgr->DomainHandler(d).lock();
                        if (!dom_handler) {
                            continue;
                        }
                        const u32 object_id = static_cast<u32>(d + 1);
                        auto dom_node = mgr->CreationNodeForObject(object_id);
                        if (!dom_node) {
                            snapshot.unsupported_entries.push_back(fmt::format(
                                "handle {:#x} domain object {} ({}) has no CreationNode", handle,
                                object_id, dom_handler->HandlerName()));
                            continue;
                        }
                        const u32 dom_node_id = ensure_node(ensure_node, dom_node.get());
                        attach_setup_commands(dom_node_id, *mgr, object_id);
                        const char* hname = dom_handler->HandlerName();
                        group.domain_objects.push_back(SavedDomainObject{
                            .object_id = object_id,
                            .node_id = dom_node_id,
                            .handler_name = hname != nullptr ? std::string{hname} : std::string{},
                        });
                    }
                }
                snapshot.session_groups.push_back(std::move(group));
            }

            const bool is_primary =
                snapshot.session_groups[git->second].handles.empty();
            snapshot.session_groups[git->second].handles.push_back(SavedSessionHandle{
                .handle = handle,
                .session_instance_id = get_object_instance_id(cs),
                .node_id = is_primary ? root_node_id : 0U,
                .is_primary = is_primary ? u8{1} : u8{0},
            });
            continue;
        }

        if (token == kreadable_token) {
            auto* re = obj->DynamicCast<Kernel::KReadableEvent*>();
            if (auto node = kernel.FindObjectCreationNode(obj.GetPointerUnsafe())) {
                const u32 node_id = ensure_node(ensure_node, node.get());
                snapshot.kernel_objects.push_back(SavedKernelObjectEntry{
                    .handle = handle,
                    .class_token = token,
                    .node_id = node_id,
                    .object_instance_id = get_object_instance_id(obj.GetPointerUnsafe()),
                    .is_signaled = read_signaled(re),
                    .type_name = type_obj.GetName(),
                });
                continue;
            }
            if (auto* parent = re->GetParent();
                parent != nullptr && parent->GetOwner() == process) {
                auto [eit, e_inserted] =
                    group_by_event.emplace(parent, snapshot.event_groups.size());
                if (e_inserted) {
                    snapshot.event_groups.push_back(SavedEventGroup{
                        .event_group_id = static_cast<u32>(snapshot.event_groups.size() + 1),
                        .is_signaled = read_signaled(re),
                    });
                }
                snapshot.event_groups[eit->second].handles.push_back(SavedEventHandle{
                    .handle = handle,
                    .is_event = 0,
                    .type_name = type_obj.GetName(),
                });
                continue;
            }
            snapshot.unsupported_entries.push_back(fmt::format(
                "handle {:#x}: KReadableEvent has neither service CreationNode nor process owner",
                handle));
            continue;
        }

        if (token == kevent_token) {
            auto* ev = obj->DynamicCast<Kernel::KEvent*>();
            if (ev != nullptr && ev->GetOwner() == process) {
                auto [eit, e_inserted] = group_by_event.emplace(ev, snapshot.event_groups.size());
                if (e_inserted) {
                    snapshot.event_groups.push_back(SavedEventGroup{
                        .event_group_id = static_cast<u32>(snapshot.event_groups.size() + 1),
                        .is_signaled = read_signaled(&ev->GetReadableEvent()),
                    });
                }
                snapshot.event_groups[eit->second].handles.push_back(SavedEventHandle{
                    .handle = handle,
                    .is_event = 1,
                    .type_name = type_obj.GetName(),
                });
                continue;
            }
            if (auto node = kernel.FindObjectCreationNode(obj.GetPointerUnsafe());
                node != nullptr && ev != nullptr) {
                const u32 node_id = ensure_node(ensure_node, node.get());
                snapshot.kernel_objects.push_back(SavedKernelObjectEntry{
                    .handle = handle,
                    .class_token = token,
                    .node_id = node_id,
                    .object_instance_id = get_object_instance_id(obj.GetPointerUnsafe()),
                    .is_signaled = read_signaled(&ev->GetReadableEvent()),
                    .type_name = type_obj.GetName(),
                });
                continue;
            }
            snapshot.unsupported_entries.push_back(fmt::format(
                "handle {:#x}: KEvent neither owned by application process nor from a service",
                handle));
            continue;
        }

        if (token == kshmem_token) {
            if (auto node = kernel.FindObjectCreationNode(obj.GetPointerUnsafe())) {
                const u32 node_id = ensure_node(ensure_node, node.get());
                snapshot.kernel_objects.push_back(SavedKernelObjectEntry{
                    .handle = handle,
                    .class_token = token,
                    .node_id = node_id,
                    .object_instance_id = get_object_instance_id(obj.GetPointerUnsafe()),
                    .is_signaled = 0,
                    .type_name = type_obj.GetName(),
                });
                continue;
            }
            snapshot.unsupported_entries.push_back(
                fmt::format("handle {:#x}: KSharedMemory has no IPC CreationNode", handle));
            continue;
        }

        snapshot.unsupported_entries.push_back(
            fmt::format("handle {:#x}: unsupported kernel object {}", handle, type_obj.GetName()));
    }

    auto& page_table = process->GetPageTable();
    const u64 addr_start = GetInteger(page_table.GetAddressSpaceStart());
    const u64 addr_end = addr_start + page_table.GetAddressSpaceSize();
    u64 addr = addr_start;
    while (addr < addr_end) {
        Kernel::KMemoryInfo info{};
        Kernel::Svc::PageInfo page_info{};
        if (page_table.QueryInfo(&info, &page_info, addr).IsError() || info.GetSize() == 0) {
            break;
        }
        const u64 next = info.GetEndAddress();
        if (next <= addr) {
            break;
        }
        addr = next;

        if ((static_cast<u32>(info.GetState()) & static_cast<u32>(Kernel::KMemoryState::Mask)) !=
            static_cast<u32>(Kernel::Svc::MemoryState::Shared)) {
            continue;
        }

        const auto perm = ToSvcSharedPermission(info.GetPermission());
        if (!perm || info.GetAttribute() != Kernel::KMemoryAttribute::None) {
            snapshot.unsupported_entries.push_back(fmt::format(
                "Shared block [{:#x}, {:#x}) has unsupported permission or attribute",
                info.GetAddress(), info.GetEndAddress()));
            continue;
        }

        Kernel::KPhysicalAddress pa{};
        if (!page_table.GetPhysicalAddress(std::addressof(pa), info.GetAddress())) {
            snapshot.unsupported_entries.push_back(fmt::format(
                "Shared block [{:#x}, {:#x}) physical address lookup failed",
                info.GetAddress(), info.GetEndAddress()));
            continue;
        }

        Kernel::KSharedMemory* matched_shmem = nullptr;
        for (const auto& shm_info : process->GetSharedMemoryList()) {
            auto* shmem = shm_info.GetSharedMemory();
            if (shmem == nullptr) {
                continue;
            }
            if (GetInteger(shmem->GetPhysicalAddress()) == GetInteger(pa) &&
                info.GetSize() == shmem->GetSize()) {
                matched_shmem = shmem;
                break;
            }
        }
        if (matched_shmem == nullptr) {
            snapshot.unsupported_entries.push_back(fmt::format(
                "Shared block [{:#x}, {:#x}) not matched in process SharedMemoryList",
                info.GetAddress(), info.GetEndAddress()));
            continue;
        }

        auto node = kernel.FindObjectCreationNode(matched_shmem);
        if (!node) {
            snapshot.unsupported_entries.push_back(fmt::format(
                "Shared block [{:#x}, {:#x}) backing KSharedMemory has no IPC CreationNode",
                info.GetAddress(), info.GetEndAddress()));
            continue;
        }

        const u32 node_id = ensure_node(ensure_node, node.get());
        snapshot.shared_mappings.push_back(SavedSharedMappingEntry{
            .address = info.GetAddress(),
            .size = info.GetSize(),
            .permission = static_cast<u32>(*perm),
            .node_id = node_id,
            .object_instance_id = get_object_instance_id(matched_shmem),
        });
    }

    snapshot.counts.reserve(count_map.size());
    for (auto& [token, acc] : count_map) {
        snapshot.counts.push_back(ObjectCountEntry{
            .class_token = acc.class_token,
            .count = acc.count,
            .type_name = std::move(acc.type_name),
        });
    }

    std::sort(snapshot.sessions.begin(), snapshot.sessions.end(),
              [](const SessionEntry& a, const SessionEntry& b) { return a.handle < b.handle; });

    const Result result = SerializeSnapshot(ar, snapshot, Version);
    if (result == Result::Success) {
        LogInventorySummary(snapshot);
    }
    return result;
}

static Result SyncSameBootEvents(Core::System& system, const ServiceInventorySnapshot& snapshot,
                                 bool apply) {
    auto* process = system.ApplicationProcess();
    if (process == nullptr) {
        return Result::NoApplication;
    }
    auto& kernel = system.Kernel();
    auto& handle_table = process->GetHandleTable();
    const u16 event_token = Kernel::KEvent::GetStaticTypeObj().GetClassToken();
    const u16 readable_token = Kernel::KReadableEvent::GetStaticTypeObj().GetClassToken();
    const auto resolve = [&](u32 handle, bool is_event) -> Kernel::KEvent* {
        if (is_event) {
            auto event = handle_table.GetObject<Kernel::KEvent>(kernel, handle);
            return event.IsNull() ? nullptr : event.GetPointerUnsafe();
        }
        auto readable = handle_table.GetObject<Kernel::KReadableEvent>(kernel, handle);
        return readable.IsNull() ? nullptr : readable->GetParent();
    };
    std::vector<std::pair<Kernel::KEvent*, bool>> targets;
    for (const auto& o : snapshot.kernel_objects) {
        if (o.class_token != event_token && o.class_token != readable_token) {
            continue;
        }
        auto* event = resolve(o.handle, o.class_token == event_token);
        if (event == nullptr) {
            LOG_ERROR(Core, "Save state: SVCI same-boot load: event handle {:#x} ({}) is gone",
                      o.handle, o.type_name);
            return Result::LayoutMismatch;
        }
        targets.emplace_back(event, o.is_signaled != 0);
    }
    for (const auto& eg : snapshot.event_groups) {
        if (eg.handles.empty()) {
            continue;
        }
        auto* event = resolve(eg.handles.front().handle, eg.handles.front().is_event != 0);
        if (event == nullptr) {
            LOG_ERROR(Core, "Save state: SVCI same-boot load: event handle {:#x} ({}) is gone",
                      eg.handles.front().handle, eg.handles.front().type_name);
            return Result::LayoutMismatch;
        }
        targets.emplace_back(event, eg.is_signaled != 0);
    }
    if (!apply) {
        return Result::Success;
    }
    size_t changed = 0;
    for (const auto& [event, signaled] : targets) {
        bool now_signaled = false;
        {
            Kernel::KScopedSchedulerLock lk{kernel};
            now_signaled = event->GetReadableEvent().IsSignaled(kernel);
        }
        if (now_signaled == signaled) {
            continue;
        }
        ++changed;
        if (signaled) {
            void(event->Signal(kernel));
        } else {
            void(event->Clear(kernel));
        }
    }
    LOG_INFO(Core, "Save state: SVCI same-boot load: {} of {} events set back to their saved state",
             changed, targets.size());
    return Result::Success;
}

Result Load(Core::System& system, Archive& ar, u32 version, const LoadContext& ctx) {
    ServiceInventorySnapshot snapshot{};
    if (const Result result = SerializeSnapshot(ar, snapshot, version);
        result != Result::Success) {
        return result;
    }

    if (!ctx.fresh_boot) {
        return SyncSameBootEvents(system, snapshot, ctx.phase != LoadPhase::Validate);
    }

    if (version < 2) {
        LOG_ERROR(Core,
                  "Save state: SVCI v{} lacks creation records required for fresh-boot load; "
                  "please re-save",
                  version);
        return Result::Unsupported;
    }

    if (ctx.phase == LoadPhase::Validate) {
        return ValidateSnapshot(system, snapshot);
    }

    return ApplySnapshot(system, snapshot);
}

bool HasValidated() {
    std::scoped_lock lk{g_validated_mutex};
    return g_validated.has_value();
}

bool HasValidatedHandle(u32 handle, u16 class_token, std::string_view type_name) {
    std::scoped_lock lk{g_validated_mutex};
    if (!g_validated.has_value()) {
        return false;
    }
    const auto it = g_validated->handles.find(handle);
    if (it == g_validated->handles.end()) {
        return false;
    }
    return it->second.class_token == class_token && it->second.type_name == type_name;
}

bool HasValidatedSessionObject(u32 handle, u32 object_id, std::string_view handler_name) {
    std::scoped_lock lk{g_validated_mutex};
    if (!g_validated.has_value() || handler_name.empty()) {
        return false;
    }
    const auto it = g_validated->sessions.find(handle);
    if (it == g_validated->sessions.end()) {
        return false;
    }
    if (object_id == 0) {
        return !it->second.is_domain && it->second.session_handler_name == handler_name;
    }
    if (!it->second.is_domain) {
        return false;
    }
    const auto dom_it = it->second.domain_handlers.find(object_id);
    return dom_it != it->second.domain_handlers.end() && dom_it->second == handler_name;
}

u32 MayCreateTimingEventCount(std::string_view name) {
    std::scoped_lock lk{g_validated_mutex};
    if (!g_validated.has_value()) {
        return 0;
    }
    if (name == "AudioOutSampleTick") {
        return g_validated->audio_out_events;
    }
    if (name == "nx2:audsmx:u drain") {
        return g_validated->audsmx_events;
    }
    if (name == "nx2:vi2 vsync") {
        return g_validated->nx2_vi2_events;
    }
    if (name == "nx2:gsv:SyncptPoll") {
        return g_validated->gsv_syncpt_events;
    }
    if (name == "nx2:vdec ready") {
        return g_validated->vdec_events;
    }
    return 0;
}

void ClearValidated() {
    std::scoped_lock lk{g_validated_mutex};
    g_validated.reset();
}

namespace {

struct DecodedRequest {
    std::array<u32, IPC::COMMAND_BUFFER_LENGTH> words{};
    bool is_tipc = false;
    u32 command_id = 0;
    std::size_t command_word = 0;
};

std::optional<DecodedRequest> DecodeRequest(std::span<const u32> cmd_buf, bool is_domain_request) {
    DecodedRequest decoded{};
    auto& words = decoded.words;
    std::copy_n(cmd_buf.begin(), (std::min)(cmd_buf.size(), words.size()), words.begin());
    IPC::CommandHeader header{};
    std::memcpy(&header, words.data(), sizeof(header));
    std::size_t offset = sizeof(header) / sizeof(u32);
    if (header.enable_handle_descriptor) {
        IPC::HandleDescriptorHeader handles{};
        std::memcpy(&handles, &words[offset], sizeof(handles));
        offset += 1 + (handles.send_current_pid ? 2 : 0) + handles.num_handles_to_copy +
                  handles.num_handles_to_move;
    }
    offset += header.num_buf_x_descriptors * 2 +
              (header.num_buf_a_descriptors + header.num_buf_b_descriptors +
               header.num_buf_w_descriptors) *
                  3;
    if (offset > words.size()) {
        return std::nullopt;
    }
    const auto c_flags = static_cast<u32>(header.buf_c_descriptor_flags.Value());
    const auto inline_flags =
        static_cast<u32>(IPC::CommandHeader::BufferDescriptorCFlag::InlineDescriptor);
    const std::size_t c_count =
        c_flags <= inline_flags ? 0 : (c_flags == inline_flags + 1 ? 1 : c_flags - 2);
    if (c_count != 0 && offset + header.data_size + c_count * 2 > words.size()) {
        return std::nullopt;
    }
    if (header.IsTipc()) {
        if (is_domain_request) {
            return std::nullopt;
        }
        decoded.is_tipc = true;
        decoded.command_id = static_cast<u32>(header.type.Value()) -
                             static_cast<u32>(IPC::CommandType::TIPC_CommandRegion);
        return decoded;
    }
    if (header.type.Value() != IPC::CommandType::Request &&
        header.type.Value() != IPC::CommandType::RequestWithContext) {
        return std::nullopt;
    }
    offset = (offset + 3) & ~std::size_t{3};
    if (is_domain_request) {
        if (offset + sizeof(IPC::DomainMessageHeader) / sizeof(u32) > words.size()) {
            return std::nullopt;
        }
        IPC::DomainMessageHeader domain{};
        std::memcpy(&domain, &words[offset], sizeof(domain));
        if (domain.command.Value() != IPC::DomainMessageHeader::CommandType::SendMessage) {
            return std::nullopt;
        }
        offset += sizeof(domain) / sizeof(u32);
    }
    if (offset + sizeof(IPC::DataPayloadHeader) / sizeof(u32) >= words.size()) {
        return std::nullopt;
    }
    IPC::DataPayloadHeader payload{};
    std::memcpy(&payload, &words[offset], sizeof(payload));
    offset += sizeof(payload) / sizeof(u32);
    if (payload.magic != Common::MakeMagic('S', 'F', 'C', 'I')) {
        return std::nullopt;
    }
    decoded.command_id = words[offset];
    decoded.command_word = offset;
    return decoded;
}

}

bool EncodedCommandMatches(std::span<const u32> cmd_buf, u32 command_id, bool is_tipc,
                           bool is_domain_request) {
    const auto decoded = DecodeRequest(cmd_buf, is_domain_request);
    return decoded && decoded->is_tipc == is_tipc && decoded->command_id == command_id;
}

std::optional<std::vector<u8>> EncodedCmifArgumentBytes(std::span<const u32> cmd_buf,
                                                        bool is_domain_request,
                                                        std::size_t byte_offset,
                                                        std::size_t byte_count) {
    const auto decoded = DecodeRequest(cmd_buf, is_domain_request);
    if (!decoded || decoded->is_tipc || byte_offset % sizeof(u32) != 0) {
        return std::nullopt;
    }
    const std::size_t first_byte = (decoded->command_word + 2) * sizeof(u32) + byte_offset;
    const std::size_t buffer_bytes = decoded->words.size() * sizeof(u32);
    if (first_byte > buffer_bytes || byte_count > buffer_bytes - first_byte) {
        return std::nullopt;
    }
    std::vector<u8> bytes(byte_count);
    std::memcpy(bytes.data(), reinterpret_cast<const u8*>(decoded->words.data()) + first_byte,
                byte_count);
    return bytes;
}

std::optional<u64> EncodedCmifArgumentU64(std::span<const u32> cmd_buf, bool is_domain_request,
                                          std::size_t byte_offset) {
    const auto bytes =
        EncodedCmifArgumentBytes(cmd_buf, is_domain_request, byte_offset, sizeof(u64));
    if (!bytes) {
        return std::nullopt;
    }
    u64 value{};
    std::memcpy(&value, bytes->data(), sizeof(value));
    return value;
}

}
