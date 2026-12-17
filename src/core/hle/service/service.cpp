// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/scope_exit.h"
#include <vector>
#include <tuple>
#include <mutex>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <chrono>
#include <algorithm>
#include <cstdlib>
#include <array>
#include <cstring>
#include <fmt/ranges.h>
#include "common/assert.h"
#include "common/logging.h"
#include "common/settings.h"
#include "core/arm/debug.h"
#include "core/core.h"
#include "core/debugger/trace_hooks.h"
#include "core/hle/ipc.h"
#include "core/hle/kernel/k_client_session.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/kernel/k_readable_event.h"
#include "core/hle/kernel/k_session.h"
#include "core/hle/kernel/k_shared_memory.h"
#include "core/hle/kernel/k_thread.h"
#include "core/hle/kernel/k_event.h"
#include "core/hle/kernel/k_transfer_memory.h"
#include "core/hle/kernel/kernel.h"
#include "core/hle/kernel/svc_common.h"
#include "core/hle/service/ipc_helpers.h"
#include "core/hle/service/kernel_helpers.h"
#include "core/hle/service/service.h"
#include "core/savestate/enabled.h"
#include "core/hle/service/unimplemented_registry.h"
#include "core/hle/service/nx2_stub_interface.h"
#include "core/hle/service/sm/sm.h"
#include "core/reporter.h"

namespace Service {

/// @brief Creates a function string for logging, complete with the name (or header code, depending
/// on what's passed in) the port name, and all the cmd_buf arguments.
[[maybe_unused]] static std::string MakeFunctionString(std::string_view name, std::string_view port_name, const u32* cmd_buf) {
    // Number of params == bits 0-5 + bits 6-11
    int num_params = (cmd_buf[0] & 0x3F) + ((cmd_buf[0] >> 6) & 0x3F);
    std::string function_string = fmt::format("fn '{}': port={}", name, port_name);
    for (int i = 1; i <= num_params; ++i)
        function_string += fmt::format(", cmd_buf[{}]={:#x}", i, cmd_buf[i]);
    return function_string;
}

ServiceFrameworkBase::ServiceFrameworkBase(Core::System& system_, const char* service_name_, u32 max_sessions_, InvokerFn* handler_invoker_)
    : SessionRequestHandler(system_.Kernel(), service_name_)
    , system{system_}
    , service_name{service_name_}
    , handler_invoker{handler_invoker_}
    , max_sessions{max_sessions_}
{}

ServiceFrameworkBase::~ServiceFrameworkBase() {
    // Wait for other threads to release access before destroying
    const auto guard = ServiceFrameworkBase::LockService();
    if (stub_event) {
        stub_context->CloseEvent(stub_event);
    }
}

namespace {

// Callers read the reply words they expect without checking how many were written, so an empty
// reply hands them the request's leftover words as data (an HDR output format, a refresh rate, a
// device id). Stub replies carry this many zeroed words.
constexpr u32 StubZeroedWords = 32;

void PushStubZeroes(IPC::ResponseBuilder& rb) {
    for (u32 i = 0; i < StubZeroedWords; ++i) {
        rb.Push<u32>(0);
    }
}

} // namespace

bool ServiceFrameworkBase::StubAllowed(HLERequestContext& ctx) {
    static const bool env_auto_stub = std::getenv("EDEN_NX2_AUTO_STUB") != nullptr;
    const auto* const caller = ctx.GetThread().GetOwnerProcess();
    if (Settings::values.use_auto_stub || env_auto_stub ||
        std::string_view{service_name}.starts_with(Nx2StubPrefix) ||
        (caller != nullptr && caller->IsSwitch2())) {
        // Logged once per command: these are still unimplemented.
        static std::mutex mutex;
        static std::set<std::pair<std::string_view, u32>> logged;
        std::scoped_lock lk{mutex};
        if (logged.emplace(service_name, ctx.GetCommand()).second) {
            LOG_WARNING(Service, "(STUBBED) {}::{} (placeholder reply)", service_name, ctx.GetCommand());
        }
        return true;
    }
    const auto& table = ctx.IsTipc() ? handlers_tipc : handlers;
    const auto it = table.find(ctx.GetCommand());
    ReportUnimplementedFunction(ctx, it == table.end() ? nullptr : &it->second);
    return false;
}

void ServiceFrameworkBase::StubReplyZeroed(HLERequestContext& ctx) {
    if (!StubAllowed(ctx)) {
        return;
    }
    IPC::ResponseBuilder rb{ctx, 2 + StubZeroedWords};
    rb.Push(ResultSuccess);
    PushStubZeroes(rb);
}

void ServiceFrameworkBase::StubReplyEvent(HLERequestContext& ctx) {
    if (!StubAllowed(ctx)) {
        return;
    }
    if (!stub_event) {
        stub_context = std::make_unique<KernelHelpers::ServiceContext>(system, service_name);
        stub_event = stub_context->CreateEvent(fmt::format("{}:StubEvent", service_name));
    }
    IPC::ResponseBuilder rb{ctx, 2 + StubZeroedWords, 1, 0};
    rb.Push(ResultSuccess);
    PushStubZeroes(rb);
    rb.PushCopyObjects(ctx, stub_event->GetReadableEvent());
}

void ServiceFrameworkBase::StubReplyInterface(HLERequestContext& ctx) {
    if (!StubAllowed(ctx)) {
        return;
    }
    ReturnNx2StubInterface(system, ctx, service_name);
}

void ServiceFrameworkBase::RegisterHandlersBase(const FunctionInfoBase* functions, std::size_t n) {
    // Usually this array is sorted by id already, so hint to insert at the end
    handlers.reserve(handlers.size() + n);
    for (std::size_t i = 0; i < n; ++i)
        handlers.emplace_hint(handlers.cend(), functions[i].expected_header, functions[i]);
}

void ServiceFrameworkBase::RegisterHandlersBaseTipc(const FunctionInfoBase* functions, std::size_t n) {
    // Usually this array is sorted by id already, so hint to insert at the end
    handlers_tipc.reserve(handlers_tipc.size() + n);
    for (std::size_t i = 0; i < n; ++i)
        handlers_tipc.emplace_hint(handlers_tipc.cend(), functions[i].expected_header, functions[i]);
}

/// Records and logs a call to an unknown command, replying with a zeroed stub when auto-stubbed.
void ServiceFrameworkBase::ReportUnimplementedFunction(HLERequestContext& ctx,
                                                       const FunctionInfoBase* info) {
    // EDEN_NX2_AUTO_STUB=1 auto-stubs every unknown command without touching the config. Switch 2
    // programs are always auto-stubbed: they still call many commands nobody has implemented.
    static const bool env_auto_stub = std::getenv("EDEN_NX2_AUTO_STUB") != nullptr;
    const auto* const caller = ctx.GetThread().GetOwnerProcess();
    const bool auto_stub = Settings::values.use_auto_stub || env_auto_stub ||
                           std::string_view{service_name}.starts_with(Nx2StubPrefix) ||
                           (caller != nullptr && caller->IsSwitch2());
    {
        // Aggregated for tools (e.g. the MCP server's unimplemented_commands): every call counts.
        auto words = ctx.CommandBuffer();
        std::string request = fmt::format("[0]={:#x}", words[0]);
        for (int i = 1; i <= 8; ++i) {
            request += fmt::format(", [{}]={:#x}", i, words[i]);
        }
        RecordUnimplementedCommand(service_name, ctx.GetCommand(),
                                   info == nullptr ? std::string{} : std::string{info->name},
                                   auto_stub, request, &ctx.GetThread());
    }
    // Auto-stubbed commands are reported once each: title 1 polls nx2:camera 29 every frame
    // (~47 calls a second), and every report wrote a Critical line, which flushes the log file.
    if (auto_stub) {
        static std::mutex reported_mutex;
        static std::set<std::pair<std::string, u32>> reported;
        std::scoped_lock lk{reported_mutex};
        if (!reported.emplace(service_name, ctx.GetCommand()).second) {
            IPC::ResponseBuilder rb{ctx, 2 + StubZeroedWords};
            rb.Push(ResultSuccess);
            PushStubZeroes(rb);
            return;
        }
    }

    auto cmd_buf = ctx.CommandBuffer();
    std::string function_name = info == nullptr ? "<unknown>" : info->name;

    fmt::memory_buffer buf;
    fmt::format_to(std::back_inserter(buf), "function '{}({})': port='{}' cmd_buf={{[0]={:#x}", ctx.GetCommand(), function_name, service_name, cmd_buf[0]);
    // The Switch 2 video decoder sessions are being reverse engineered: dump whole requests.
    const int last_word = std::string_view{service_name}.starts_with("nx2:vdec") ? 47 : 8;
    for (int i = 1; i <= last_word; ++i)
        fmt::format_to(std::back_inserter(buf), ", [{}]={:#x}", i, cmd_buf[i]);
    buf.push_back('}');

    system.GetReporter().SaveUnimplementedFunctionReport(ctx, ctx.GetCommand(), function_name, service_name);
    UNIMPLEMENTED_MSG("Unknown / unimplemented {}", fmt::to_string(buf));
    if (auto_stub) {
        LOG_WARNING(Service, "Using auto stub fallback (repeats of this command are not logged)");
        IPC::ResponseBuilder rb{ctx, 2 + StubZeroedWords};
        rb.Push(ResultSuccess);
        PushStubZeroes(rb);
    }
}

void ServiceFrameworkBase::InvokeRequest(HLERequestContext& ctx) {
    auto it = handlers.find(ctx.GetCommand());
    FunctionInfoBase const* info = it == handlers.end() ? nullptr : &it->second;
    if (info == nullptr || info->handler_callback == nullptr)
        return ReportUnimplementedFunction(ctx, info);

    LOG_TRACE(Service, "{}", MakeFunctionString(info->name, GetServiceName(), ctx.CommandBuffer()));
    // EDEN_NX2_IPC_TRACE=1 logs every dispatched command and the result word it returned.
    static const bool ipc_trace = std::getenv("EDEN_NX2_IPC_TRACE") != nullptr;
    if (ipc_trace) {
        LOG_INFO(Service, "ipc {}::{} ({}) thread {:#x}", service_name, ctx.GetCommand(),
                 info->name, ctx.GetThread().GetThreadId());
    }
    handler_invoker(this, info->handler_callback, ctx);
    if (ipc_trace) {
        // Response layout: [0..1] header, then 'SFCO', version, result.
        const auto* cmd_buf = ctx.CommandBuffer();
        for (int i = 0; i < 12; ++i) {
            if (cmd_buf[i] == 0x4F434653) {  // "SFCO"
                if (cmd_buf[i + 2] != 0) {
                    LOG_INFO(Service, "ipc {}::{} -> result {:#x}", service_name, ctx.GetCommand(),
                             cmd_buf[i + 2]);
                }
                break;
            }
        }
    }
}

void ServiceFrameworkBase::InvokeRequestTipc(HLERequestContext& ctx) {
    auto it = handlers_tipc.find(ctx.GetCommand());
    FunctionInfoBase const* info = it == handlers_tipc.end() ? nullptr : &it->second;
    if (info == nullptr || info->handler_callback == nullptr)
        return ReportUnimplementedFunction(ctx, info);

    LOG_TRACE(Service, "{}", MakeFunctionString(info->name, GetServiceName(), ctx.CommandBuffer()));
    static const bool ipc_trace = std::getenv("EDEN_NX2_IPC_TRACE") != nullptr;
    if (ipc_trace) {
        const auto* w = ctx.CommandBuffer();
        LOG_INFO(Service, "tipc {}::{} ({}) [2]={:#x} [3]={:#x} [4]={:#x}", service_name,
                 ctx.GetCommand(), info->name, w[2], w[3], w[4]);
    }
    handler_invoker(this, info->handler_callback, ctx);
}

namespace {
constexpr std::size_t MaxCapturedBufferBytes = 64 * 1024;
constexpr std::size_t MaxTotalCapturedBytes = 128 * 1024;

bool IsSetupCommandForTracking(std::string_view service_name, u32 command, bool is_tipc) {
    if (is_tipc) {
        return false;
    }
    if (service_name == "fsp-srv") {
        return command == 1 || command == 210; // SetCurrentProcess
    }
    if (service_name == "nx2:nvsrv" || service_name == "nvdrv") {
        return command == 0 || command == 2 || command == 3 ||
               command == 8; // Open, Close, Initialize, SetAruid
    }
    if (service_name.starts_with("acc:")) {
        return command == 100 || command == 101 ||
               command == 140; // InitializeApplicationInfo*
    }
    if (service_name == "hid") {
        // The game's controller setup: without it a fresh-boot load gets no input (npads never
        // activated for its applet resource). Activate*, StartSixAxisSensor,
        // SetSupportedNpadStyleSet/IdType, ActivateNpad(WithRevision), SetNpadJoyHoldType,
        // SetNpadJoyAssignmentMode*, SetNpadHandheldActivationMode.
        switch (command) {
        case 1:   // ActivateDebugPad
        case 11:  // ActivateTouchScreen
        case 21:  // ActivateMouse
        case 31:  // ActivateKeyboard
        case 66:  // StartSixAxisSensor
        case 82:  // ActivateGesture
        case 100: // SetSupportedNpadStyleSet
        case 102: // SetSupportedNpadIdType
        case 103: // ActivateNpad
        case 109: // ActivateNpadWithRevision
        case 120: // SetNpadJoyHoldType
        case 122: // SetNpadJoyAssignmentModeSingleByDefault
        case 123: // SetNpadJoyAssignmentModeSingle
        case 124: // SetNpadJoyAssignmentModeDual
        case 128: // SetNpadHandheldActivationMode
            return true;
        default:
            return false;
        }
    }
    return false;
}

CapturedIpcRequest CaptureIncomingRequest(
    const HLERequestContext& ctx, std::string_view service_name,
    const std::array<u32, IPC::COMMAND_BUFFER_LENGTH>& saved_cmd_buf, u32 saved_cmd_id,
    bool saved_is_tipc, bool saved_is_domain_req) {
    CapturedIpcRequest req{};
    req.is_tipc = saved_is_tipc;
    req.is_domain_request = saved_is_domain_req;
    req.command_id = saved_cmd_id;

    std::size_t used_words = saved_cmd_buf.size();
    while (used_words > 2 && saved_cmd_buf[used_words - 1] == 0) {
        --used_words;
    }
    req.cmd_buf.assign(saved_cmd_buf.begin(), saved_cmd_buf.begin() + used_words);

    if (!ctx.IncomingMoveHandles().empty()) {
        req.has_unsupported_input = true;
    }
    const auto& copy_handles = ctx.IncomingCopyHandles();
    for (std::size_t i = 0; i < copy_handles.size(); ++i) {
        const Handle h = copy_handles[i];
        if (h == Kernel::Svc::PseudoHandle::CurrentProcess) {
            continue;
        }
        if (service_name == "nx2:vi2" && saved_is_tipc && saved_cmd_id == 32) {
            // DuplicateNativeEvent ignores the incoming handle and looks up the slot index.
            continue;
        }
        if (auto tm = const_cast<HLERequestContext&>(ctx).GetObjectFromHandle<Kernel::KTransferMemory>(h);
            tm.IsNotNull()) {
            req.transfer_memory.push_back(CapturedTransferMemory{
                .copy_index = static_cast<u16>(i),
                .address = GetInteger(tm->GetSourceAddress()),
                .size = tm->GetSize(),
                .permission = static_cast<u32>(tm->GetOwnerPermission()),
            });
            continue;
        }
        req.has_unsupported_input = true;
    }

    std::size_t total_bytes = 0;
    const auto& x_descs = ctx.BufferDescriptorX();
    req.buffer_x.reserve(x_descs.size());
    for (std::size_t i = 0; i < x_descs.size(); ++i) {
        const std::size_t sz = x_descs[i].Size();
        if (sz > MaxCapturedBufferBytes || total_bytes + sz > MaxTotalCapturedBytes) {
            req.has_unsupported_input = true;
            break;
        }
        total_bytes += sz;
        const auto span = ctx.ReadBufferX(i);
        req.buffer_x.emplace_back(span.begin(), span.end());
    }

    const auto& a_descs = ctx.BufferDescriptorA();
    req.buffer_a.reserve(a_descs.size());
    for (std::size_t i = 0; i < a_descs.size(); ++i) {
        const std::size_t sz = a_descs[i].Size();
        if (sz > MaxCapturedBufferBytes || total_bytes + sz > MaxTotalCapturedBytes) {
            req.has_unsupported_input = true;
            break;
        }
        total_bytes += sz;
        const auto span = ctx.ReadBufferA(i);
        req.buffer_a.emplace_back(span.begin(), span.end());
    }

    return req;
}

// EDEN_NX2_IPC_SUMMARY: every 5 s, log how often each service command ran and with which result
// since the last summary (finds a game polling something that never becomes ready).
void CountRequest(const std::string& service, u32 command, u32 type, u32 result) {
    static const bool enabled = std::getenv("EDEN_NX2_IPC_SUMMARY") != nullptr;
    if (!enabled) {
        return;
    }
    static std::mutex mutex;
    static std::map<std::tuple<std::string, u32, u32, u32>, u32> counts;
    static auto last = std::chrono::steady_clock::now();
    std::scoped_lock lock{mutex};
    ++counts[{service, command, type, result}];
    const auto now = std::chrono::steady_clock::now();
    if (now - last < std::chrono::seconds{5}) {
        return;
    }
    last = now;
    std::vector<std::pair<u32, std::string>> lines;
    for (const auto& [key, count] : counts) {
        lines.emplace_back(count, fmt::format("{}::{}{} -> {:#x}", std::get<0>(key), std::get<1>(key),
                                              std::get<2>(key) >= 16 ? " (tipc)" : "",
                                              std::get<3>(key)));
    }
    std::sort(lines.begin(), lines.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::string text;
    for (size_t i = 0; i < std::min<size_t>(lines.size(), 24); ++i) {
        text += fmt::format(" | {}x {}", lines[i].first, lines[i].second);
    }
    LOG_INFO(Service, "ipc summary ({} kinds){}", lines.size(), text);
    counts.clear();
}
} // Anonymous namespace

/// Handles one IPC request by command type, counting it and reporting it to the trace hook.
Result ServiceFrameworkBase::HandleSyncRequest(Kernel::KServerSession& session,
                                               HLERequestContext& ctx) {
    const auto guard = LockService();
    // Request words for a trace observer, copied before the reply overwrites them.
    const auto ipc_hook = Core::Trace::g_ipc_hook.load(std::memory_order_relaxed);
    std::array<u32, 16> request_words{};
    if (ipc_hook != nullptr) {
        std::memcpy(request_words.data(), ctx.CommandBuffer(), sizeof(request_words));
    }

    const auto cmd_type = ctx.GetCommandType();
    const bool is_normal_request = cmd_type == IPC::CommandType::Request ||
                                   cmd_type == IPC::CommandType::RequestWithContext ||
                                   ctx.IsTipc();
    const auto* app_proc = system.ApplicationProcess();
    // Save states: record how the game created its service objects (replayed on a load).
    const bool track_creation = Core::SaveState::Enabled() && !ctx.IsReplay() &&
                                is_normal_request && app_proc != nullptr &&
                                ctx.GetThread().GetOwnerProcess() == app_proc;
    std::array<u32, IPC::COMMAND_BUFFER_LENGTH> saved_cmd_buf; // filled and read only when track_creation
    u32 saved_cmd_id = 0;
    bool saved_is_tipc = false;
    bool saved_is_domain_req = false;
    u32 saved_domain_obj_id = 0;
    if (track_creation) {
        std::memcpy(saved_cmd_buf.data(), ctx.CommandBuffer(), sizeof(saved_cmd_buf));
        saved_cmd_id = ctx.GetCommand();
        saved_is_tipc = ctx.IsTipc();
        saved_is_domain_req = ctx.HasDomainMessageHeader();
        if (saved_is_domain_req) {
            saved_domain_obj_id = ctx.GetDomainMessageHeader().object_id;
        }
    }
    SCOPE_EXIT {
        const auto* cmd_buf = ctx.CommandBuffer();
        u32 result_word = 0;
        const u32 type = static_cast<u32>(ctx.GetCommandType());
        if (type >= 16) {
            result_word = cmd_buf[2];
        } else {
            for (int i = 0; i < 12; ++i) {
                if (cmd_buf[i] == 0x4F434653) { // "SFCO"
                    result_word = cmd_buf[i + 2];
                    break;
                }
            }
        }
        CountRequest(service_name, ctx.GetCommand(), type, result_word);
        if (ipc_hook != nullptr) {
            const auto& table = type >= 16 ? handlers_tipc : handlers;
            const auto it = table.find(ctx.GetCommand());
            ipc_hook(Core::Trace::IpcCall{
                .service = service_name,
                .function = it != table.end() && it->second.name ? it->second.name : "",
                .command = ctx.GetCommand(),
                .type = type,
                .result = result_word,
                .thread_id = ctx.GetThread().GetThreadId(),
                .request = request_words,
            });
        }
    };

    Result result = ResultSuccess;

    switch (ctx.GetCommandType()) {
    case IPC::CommandType::Close:
    case IPC::CommandType::TIPC_Close: {
        IPC::ResponseBuilder rb{ctx, 2};
        rb.Push(ResultSuccess);
        result = IPC::ResultSessionClosed;
        break;
    }
    case IPC::CommandType::ControlWithContext:
    case IPC::CommandType::Control: {
        system.ServiceManager().InvokeControlRequest(ctx);
        break;
    }
    case IPC::CommandType::RequestWithContext:
    case IPC::CommandType::Request: {
        InvokeRequest(ctx);
        break;
    }
    default:
        if (ctx.IsTipc()) {
            InvokeRequestTipc(ctx);
            break;
        }

        UNIMPLEMENTED_MSG("command_type={}", ctx.GetCommandType());
        break;
    }

    // Record HLE creation metadata before WriteToOutgoingCommandBuffer moves/closes objects.
    std::vector<std::pair<std::size_t, std::shared_ptr<const CreationNode>>> pending_domain_nodes;
    std::shared_ptr<SessionRequestManager> tracking_mgr;
    if (track_creation && system.IsPoweredOn() && !ctx.GetIsDeferred() &&
        result != IPC::ResultSessionClosed) {
        const u32 data_offset = ctx.GetDataPayloadOffset();
        const u32 reply_result =
            data_offset < IPC::COMMAND_BUFFER_LENGTH ? ctx.CommandBuffer()[data_offset] : 0;
        const std::string_view svc_name{service_name};
        const bool is_setup = IsSetupCommandForTracking(svc_name, saved_cmd_id, saved_is_tipc);
        const bool has_outputs = ctx.HasOutgoingObjects() && svc_name != "sm:";
        if (reply_result == ResultSuccess.raw && (is_setup || has_outputs)) {
            tracking_mgr = ctx.GetManager();
            if (tracking_mgr) {
                CapturedIpcRequest req = CaptureIncomingRequest(
                    ctx, svc_name, saved_cmd_buf, saved_cmd_id, saved_is_tipc,
                    saved_is_domain_req);
                if (is_setup) {
                    tracking_mgr->AddSetupCommand(saved_domain_obj_id, req);
                }
                if (has_outputs) {
                    auto parent_node = tracking_mgr->CreationNodeForObject(saved_domain_obj_id);
                    const u32 setup_count = tracking_mgr->SetupCommandCount(saved_domain_obj_id);

                    const auto& dom_objs = ctx.OutgoingDomainObjects();
                    std::size_t dom_idx = tracking_mgr->DomainHandlerCount();
                    for (std::size_t i = 0; i < dom_objs.size(); ++i) {
                        if (!dom_objs[i]) {
                            continue;
                        }
                        const char* hname = dom_objs[i]->HandlerName();
                        auto node = MakeCreationNode(
                            CreationKind::IpcCommand,
                            hname != nullptr ? std::string{hname} : std::string{}, parent_node, req,
                            IpcResultKind::DomainObject, static_cast<u16>(i), setup_count);
                        pending_domain_nodes.emplace_back(dom_idx++, std::move(node));
                    }

                    const auto record_handle_object = [&](Kernel::KAutoObject* obj,
                                                          IpcResultKind session_kind,
                                                          IpcResultKind event_kind,
                                                          IpcResultKind shmem_kind,
                                                          u16 index) {
                        if (obj == nullptr) {
                            return;
                        }
                        if (auto* cs = obj->DynamicCast<Kernel::KClientSession*>()) {
                            if (const auto* parent = cs->GetParent()) {
                                if (auto child_mgr = kernel.FindSessionRequestManager(
                                        &parent->GetServerSession())) {
                                    const char* hname = child_mgr->HasSessionHandler()
                                                            ? child_mgr->SessionHandler().HandlerName()
                                                            : "";
                                    child_mgr->SetRootCreationNode(MakeCreationNode(
                                        CreationKind::IpcCommand,
                                        hname != nullptr ? std::string{hname} : std::string{},
                                        parent_node, req, session_kind, index, setup_count));
                                }
                            }
                            return;
                        }
                        if (obj->DynamicCast<Kernel::KReadableEvent*>() != nullptr) {
                            kernel.SetObjectCreationNode(
                                obj,
                                MakeCreationNode(CreationKind::IpcCommand, std::string{svc_name},
                                                 parent_node, req, event_kind, index, setup_count),
                                false);
                            return;
                        }
                        if (obj->DynamicCast<Kernel::KEvent*>() != nullptr) {
                            const auto kind = session_kind == IpcResultKind::MoveSession
                                                  ? IpcResultKind::MoveEvent
                                                  : IpcResultKind::CopyEvent;
                            kernel.SetObjectCreationNode(
                                obj,
                                MakeCreationNode(CreationKind::IpcCommand, std::string{svc_name},
                                                 parent_node, req, kind, index, setup_count),
                                false);
                            return;
                        }
                        if (obj->DynamicCast<Kernel::KSharedMemory*>() != nullptr) {
                            kernel.SetObjectCreationNode(
                                obj,
                                MakeCreationNode(CreationKind::IpcCommand, std::string{svc_name},
                                                 parent_node, req, shmem_kind, index, setup_count),
                                false);
                        }
                    };

                    const auto& copy_objs = ctx.OutgoingCopyObjects();
                    for (std::size_t i = 0; i < copy_objs.size(); ++i) {
                        record_handle_object(copy_objs[i], IpcResultKind::CopySession,
                                             IpcResultKind::CopyReadableEvent,
                                             IpcResultKind::CopySharedMemory, static_cast<u16>(i));
                    }
                    const auto& move_objs = ctx.OutgoingMoveObjects();
                    for (std::size_t i = 0; i < move_objs.size(); ++i) {
                        record_handle_object(move_objs[i], IpcResultKind::MoveSession,
                                             IpcResultKind::MoveReadableEvent,
                                             IpcResultKind::MoveSharedMemory, static_cast<u16>(i));
                    }
                }
            }
        }
    }

    // If emulation was shutdown, we are closing service threads, do not write the response back to
    // memory that may be shutting down as well.
    if (system.IsPoweredOn()) {
        if (ctx.WriteToOutgoingCommandBuffer().IsSuccess() && tracking_mgr) {
            for (auto& [idx, node] : pending_domain_nodes) {
                tracking_mgr->SetDomainCreationNode(idx, std::move(node));
            }
        }
    }

    return result;
}

namespace {
/// Backing store of RecordUnimplementedCommand. records is guarded by mutex; origin is the time
/// first_seen_us counts from.
struct UnimplementedRegistry {
    std::mutex mutex;
    std::vector<UnimplementedCommandRecord> records;
    std::chrono::steady_clock::time_point origin = std::chrono::steady_clock::now();
};
/// Process-wide registry, created on first use.
UnimplementedRegistry& Registry() {
    static UnimplementedRegistry registry;
    return registry;
}
} // namespace

/// Counts a call to an unimplemented command; the first call is stored and sent to the hook.
void RecordUnimplementedCommand(const std::string& service, u32 command,
                                const std::string& function, bool auto_stubbed,
                                const std::string& request_words, const Kernel::KThread* caller) {
    auto& registry = Registry();
    const auto bump = [&] {
        for (auto& record : registry.records) {
            if (record.command == command && record.service == service) {
                ++record.count;
                return true;
            }
        }
        return false;
    };
    {
        std::scoped_lock lock{registry.mutex};
        if (bump()) {
            return;
        }
    }
    // First call: who made it (outside the lock, symbolizing takes a while), only when an
    // observer (the MCP server) is listening. The caller waits in its sync request, so its saved
    // context is current.
    std::string backtrace;
    if (caller != nullptr && g_unimplemented_hook.load(std::memory_order_acquire) != nullptr) {
        for (const auto& frame : Core::GetBacktrace(caller)) {
            backtrace += fmt::format("{}+{:#x} {}\n", frame.module, frame.offset, frame.name);
            if (std::count(backtrace.begin(), backtrace.end(), '\n') >= 16) {
                break;
            }
        }
    }
    UnimplementedCommandRecord record;
    {
        std::scoped_lock lock{registry.mutex};
        if (bump()) {
            return; // another thread recorded it meanwhile
        }
        const auto elapsed = std::chrono::steady_clock::now() - registry.origin;
        record = UnimplementedCommandRecord{
            .service = service,
            .command = command,
            .function = function,
            .count = 1,
            .auto_stubbed = auto_stubbed,
            .first_seen_us = static_cast<u64>(
                std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()),
            .first_request = request_words,
            .first_backtrace = std::move(backtrace),
        };
        registry.records.push_back(record);
    }
    if (const auto hook = g_unimplemented_hook.load(std::memory_order_acquire)) {
        hook(record);
    }
}

std::vector<UnimplementedCommandRecord> GetUnimplementedCommands() {
    auto& registry = Registry();
    std::scoped_lock lock{registry.mutex};
    return registry.records;
}

void ClearUnimplementedCommands() {
    auto& registry = Registry();
    std::scoped_lock lock{registry.mutex};
    registry.records.clear();
}

} // namespace Service
