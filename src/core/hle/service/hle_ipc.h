// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>
#include <boost/container/static_vector.hpp>

#include "common/assert.h"
#include "common/common_types.h"
#include "common/concepts.h"
#include "common/swap.h"
#include "core/hle/ipc.h"
#include "core/hle/kernel/k_handle_table.h"
#include "core/hle/kernel/svc_common.h"
#include "core/savestate/enabled.h"

union Result;

namespace Core::Memory {
class Memory;
}

namespace IPC {
struct ResponseBuilder;
}

namespace Service {
class ServiceFrameworkBase;
class ServerManager;
}

namespace Kernel {
class KAutoObject;
class KernelCore;
class KHandleTable;
class KProcess;
class KServerSession;
template <typename T>
class KScopedAutoObject;
class KThread;
}

namespace Service {

using Handle = Kernel::Handle;

class HLERequestContext;

class SessionRequestHandler : public std::enable_shared_from_this<SessionRequestHandler> {
public:
    SessionRequestHandler(Kernel::KernelCore& kernel_, const char* service_name_);
    virtual ~SessionRequestHandler();

    virtual Result HandleSyncRequest(Kernel::KServerSession& session,
                                     HLERequestContext& context) = 0;

    [[nodiscard]] const char* HandlerName() const noexcept {
        return handler_name;
    }

    struct SaveStateBlob {
        u32 kind = 0;
        std::vector<u8> data;
        std::string refusal;
    };
    virtual bool CaptureSaveState(SaveStateBlob& out) {
        (void)out;
        return false;
    }
    virtual bool RestoreSaveState(const SaveStateBlob& blob) {
        (void)blob;
        return false;
    }
    enum class SameBootPolicy : u8 { Refuse, Restore, KeepCurrent };
    virtual SameBootPolicy SaveStateSameBootPolicy() const {
        return SameBootPolicy::Refuse;
    }
    virtual bool RestoreSaveStateSameBoot(const SaveStateBlob& blob) {
        (void)blob;
        return false;
    }
    virtual bool CanRestoreSaveStateSameBoot(const SaveStateBlob& blob, std::string& why) {
        (void)blob;
        (void)why;
        return true;
    }
    virtual bool HoldForSaveState(std::string& why) {
        (void)why;
        return true;
    }
    virtual void ReleaseSaveStateHold() {}
    virtual void FinishSaveStateRestore() {}

protected:
    Kernel::KernelCore& kernel;

private:
    const char* handler_name;
};

using SessionRequestHandlerWeakPtr = std::weak_ptr<SessionRequestHandler>;
using SessionRequestHandlerPtr = std::shared_ptr<SessionRequestHandler>;
using SessionRequestHandlerFactory = std::function<SessionRequestHandlerPtr()>;

struct CapturedTransferMemory {
    u16 copy_index = 0;
    u64 address = 0;
    u64 size = 0;
    u32 permission = 0;
};

struct CapturedIpcRequest {
    bool is_tipc = false;
    bool is_domain_request = false;
    bool has_unsupported_input = false;
    u32 command_id = 0;
    std::vector<u32> cmd_buf;
    std::vector<std::vector<u8>> buffer_x;
    std::vector<std::vector<u8>> buffer_a;
    std::vector<CapturedTransferMemory> transfer_memory;
};

enum class CreationKind : u8 {
    NamedPort = 1,
    SmService = 2,
    SmStubService = 3,
    IpcCommand = 4,
};

enum class IpcResultKind : u8 {
    None = 0,
    DomainObject = 1,
    MoveSession = 2,
    CopySession = 3,
    CopyReadableEvent = 4,
    MoveReadableEvent = 5,
    CopySharedMemory = 6,
    MoveSharedMemory = 7,
    CopyEvent = 8,
    MoveEvent = 9,
};

struct CreationNode {
    struct SetupCommandLog {
        mutable std::mutex mutex;
        std::vector<CapturedIpcRequest> commands;
    };

    u64 id = 0;
    CreationKind kind{};
    std::string name;
    std::shared_ptr<const CreationNode> parent;
    CapturedIpcRequest request;
    IpcResultKind result_kind = IpcResultKind::None;
    u16 result_index = 0;
    u32 parent_setup_count = 0;
    mutable std::shared_ptr<SetupCommandLog> setup_log;
};

[[nodiscard]] std::shared_ptr<const CreationNode> MakeCreationNode(
    CreationKind kind, std::string name, std::shared_ptr<const CreationNode> parent = nullptr,
    CapturedIpcRequest request = {}, IpcResultKind result_kind = IpcResultKind::None,
    u16 result_index = 0, u32 parent_setup_count = 0);

[[nodiscard]] bool IsSetupCommandForTracking(std::string_view service_name, u32 command, bool is_tipc);
[[nodiscard]] bool IsReplayableCreationCommand(std::string_view service_name, u32 command, bool is_tipc);

class SessionRequestManager final {
public:
    explicit SessionRequestManager(Kernel::KernelCore& kernel,
                                   Service::ServerManager& server_manager);
    ~SessionRequestManager();

    bool IsDomain() const {
        return is_domain;
    }

    void ConvertToDomain() {
        if (!Core::SaveState::Enabled()) {
            domain_handlers = {session_handler};
            is_domain = true;
            return;
        }
        std::scoped_lock lk{creation_mutex};
        domain_handlers = {session_handler};
        domain_creation_nodes = {root_creation_node};
        domain_setup_commands.clear();
        domain_setup_commands.push_back(std::move(root_setup_commands));
        root_setup_commands.clear();
        is_domain = true;
    }

    void ConvertToDomainOnRequestEnd() {
        convert_to_domain = true;
    }

    std::size_t DomainHandlerCount() const {
        return domain_handlers.size();
    }

    bool HasSessionHandler() const {
        return session_handler != nullptr;
    }

    SessionRequestHandler& SessionHandler() {
        return *session_handler;
    }

    const SessionRequestHandler& SessionHandler() const {
        return *session_handler;
    }

    SessionRequestHandlerPtr SessionHandlerPtr() const {
        return session_handler;
    }

    void CloseDomainHandler(std::size_t index) {
        if (index < DomainHandlerCount()) {
            domain_handlers[index] = nullptr;
            if (!Core::SaveState::Enabled()) {
                return;
            }
            std::scoped_lock lk{creation_mutex};
            if (index < domain_creation_nodes.size()) {
                domain_creation_nodes[index].reset();
            }
        } else {
            ASSERT_MSG(false, "Unexpected handler index {}", index);
        }
    }

    SessionRequestHandlerWeakPtr DomainHandler(std::size_t index) const {
        ASSERT_MSG(index < DomainHandlerCount(), "Unexpected handler index {}", index);
        return domain_handlers.at(index);
    }

    void AppendDomainHandler(SessionRequestHandlerPtr&& handler) {
        domain_handlers.emplace_back(std::move(handler));
        if (!Core::SaveState::Enabled()) {
            return;
        }
        std::scoped_lock lk{creation_mutex};
        domain_creation_nodes.resize(domain_handlers.size());
        domain_setup_commands.resize(domain_handlers.size());
    }

    void ResizeDomainHandlers(std::size_t count) {
        domain_handlers.resize(count);
        std::scoped_lock lk{creation_mutex};
        domain_creation_nodes.resize(count);
        domain_setup_commands.resize(count);
    }

    void SetDomainHandler(std::size_t index, SessionRequestHandlerPtr handler,
                          std::shared_ptr<const CreationNode> node = nullptr) {
        if (index >= domain_handlers.size()) {
            ResizeDomainHandlers(index + 1);
        }
        domain_handlers[index] = std::move(handler);
        std::scoped_lock lk{creation_mutex};
        if (index >= domain_creation_nodes.size()) {
            domain_creation_nodes.resize(domain_handlers.size());
        }
        domain_creation_nodes[index] = std::move(node);
    }

    void SetSessionHandler(SessionRequestHandlerPtr&& handler) {
        session_handler = std::move(handler);
    }

    void SetRootCreationNode(std::shared_ptr<const CreationNode> node) {
        std::scoped_lock lk{creation_mutex};
        root_creation_node = std::move(node);
        if (is_domain && !domain_creation_nodes.empty()) {
            domain_creation_nodes[0] = root_creation_node;
        }
    }

    [[nodiscard]] std::shared_ptr<const CreationNode> CreationNodeForObject(u32 object_id) const {
        std::scoped_lock lk{creation_mutex};
        if (!is_domain || object_id == 0) {
            return root_creation_node;
        }
        const std::size_t idx = static_cast<std::size_t>(object_id - 1);
        if (idx < domain_creation_nodes.size()) {
            return domain_creation_nodes[idx];
        }
        return nullptr;
    }

    void SetDomainCreationNode(std::size_t index, std::shared_ptr<const CreationNode> node) {
        std::scoped_lock lk{creation_mutex};
        if (index >= domain_creation_nodes.size()) {
            domain_creation_nodes.resize(index + 1);
        }
        domain_creation_nodes[index] = std::move(node);
    }

    void AddSetupCommand(u32 object_id, CapturedIpcRequest req) {
        std::scoped_lock lk{creation_mutex};
        const auto append_to_node = [&](const std::shared_ptr<const CreationNode>& node) {
            if (!node) {
                return;
            }
            if (!node->setup_log) {
                node->setup_log = std::make_shared<CreationNode::SetupCommandLog>();
            }
            std::scoped_lock log_lk{node->setup_log->mutex};
            node->setup_log->commands.push_back(req);
        };
        if (!is_domain || object_id == 0) {
            append_to_node(root_creation_node);
            root_setup_commands.push_back(std::move(req));
            return;
        }
        const std::size_t idx = static_cast<std::size_t>(object_id - 1);
        if (idx >= domain_creation_nodes.size()) {
            domain_creation_nodes.resize(idx + 1);
        }
        if (idx >= domain_setup_commands.size()) {
            domain_setup_commands.resize(idx + 1);
        }
        const auto& target_node = (idx == 0 && !domain_creation_nodes[idx])
                                      ? root_creation_node
                                      : domain_creation_nodes[idx];
        append_to_node(target_node);
        domain_setup_commands[idx].push_back(std::move(req));
    }

    void RestoreSetupCommandsFromNode(u32 object_id) {
        std::scoped_lock lk{creation_mutex};
        if (!is_domain || object_id == 0) {
            if (!root_creation_node || !root_creation_node->setup_log) {
                return;
            }
            std::scoped_lock log_lk{root_creation_node->setup_log->mutex};
            root_setup_commands = root_creation_node->setup_log->commands;
            return;
        }
        const std::size_t idx = static_cast<std::size_t>(object_id - 1);
        std::shared_ptr<const CreationNode> target_node;
        if (idx < domain_creation_nodes.size()) {
            target_node = domain_creation_nodes[idx];
        }
        if (idx == 0 && !target_node) {
            target_node = root_creation_node;
        }
        if (!target_node || !target_node->setup_log) {
            return;
        }
        if (idx >= domain_setup_commands.size()) {
            domain_setup_commands.resize(idx + 1);
        }
        std::scoped_lock log_lk{target_node->setup_log->mutex};
        domain_setup_commands[idx] = target_node->setup_log->commands;
    }

    [[nodiscard]] u32 SetupCommandCount(u32 object_id) const {
        std::scoped_lock lk{creation_mutex};
        if (!is_domain || object_id == 0) {
            return static_cast<u32>(root_setup_commands.size());
        }
        const std::size_t idx = static_cast<std::size_t>(object_id - 1);
        if (idx < domain_setup_commands.size()) {
            return static_cast<u32>(domain_setup_commands[idx].size());
        }
        return 0;
    }

    [[nodiscard]] std::vector<CapturedIpcRequest> SnapshotSetupCommands(u32 object_id) const {
        std::scoped_lock lk{creation_mutex};
        if (!is_domain) {
            return root_setup_commands;
        }
        if (object_id == 0) {
            if (!domain_setup_commands.empty() && !domain_setup_commands[0].empty()) {
                return domain_setup_commands[0];
            }
            return root_setup_commands;
        }
        const std::size_t idx = static_cast<std::size_t>(object_id - 1);
        if (idx < domain_setup_commands.size()) {
            return domain_setup_commands[idx];
        }
        return {};
    }

    bool HasSessionRequestHandler(const HLERequestContext& context) const;

    Result HandleDomainSyncRequest(Kernel::KServerSession* server_session,
                                   HLERequestContext& context);
    Result CompleteSyncRequest(Kernel::KServerSession* server_session, HLERequestContext& context);

    Service::ServerManager& GetServerManager() {
        return server_manager;
    }


    bool GetIsInitializedForSm() const {
        return is_initialized_for_sm;
    }

    void SetIsInitializedForSm() {
        is_initialized_for_sm = true;
    }

private:
    bool convert_to_domain{};
    bool is_domain{};
    bool is_initialized_for_sm{};
    SessionRequestHandlerPtr session_handler;
    std::vector<SessionRequestHandlerPtr> domain_handlers;
    mutable std::mutex creation_mutex;
    std::shared_ptr<const CreationNode> root_creation_node;
    std::vector<std::shared_ptr<const CreationNode>> domain_creation_nodes;
    std::vector<CapturedIpcRequest> root_setup_commands;
    std::vector<std::vector<CapturedIpcRequest>> domain_setup_commands;

private:
    Kernel::KernelCore& kernel;
    Service::ServerManager& server_manager;
};

class HLERequestContext {
public:
    explicit HLERequestContext(Kernel::KernelCore& kernel, Core::Memory::Memory& memory, Kernel::KServerSession* session, Kernel::KThread* thread);
    ~HLERequestContext();

    HLERequestContext(const HLERequestContext&) = delete;
    HLERequestContext& operator=(const HLERequestContext&) = delete;

    [[nodiscard]] u32* CommandBuffer() {
        return cmd_buf.data();
    }

    [[nodiscard]] const u32* CommandBuffer() const {
        return cmd_buf.data();
    }

    [[nodiscard]] Kernel::KServerSession* Session() {
        return server_session;
    }

    Result PopulateFromIncomingCommandBuffer(u32_le* src_cmdbuf);

    Result WriteToOutgoingCommandBuffer();

    [[nodiscard]] u32_le GetHipcCommand() const {
        return command;
    }

    [[nodiscard]] u32_le GetTipcCommand() const {
        return static_cast<u32_le>(command_header->type.Value()) -
               static_cast<u32_le>(IPC::CommandType::TIPC_CommandRegion);
    }

    [[nodiscard]] u32_le GetCommand() const {
        return command_header->IsTipc() ? GetTipcCommand() : GetHipcCommand();
    }

    [[nodiscard]] bool IsTipc() const {
        return command_header->IsTipc();
    }

    [[nodiscard]] IPC::CommandType GetCommandType() const {
        return command_header->type;
    }

    [[nodiscard]] u64 GetPID() const {
        return pid;
    }

    [[nodiscard]] u32 GetDataPayloadOffset() const {
        return data_payload_offset;
    }

    [[nodiscard]] const boost::container::static_vector<IPC::BufferDescriptorX, 16>& BufferDescriptorX() const {
        return buffer_x_descriptors;
    }

    [[nodiscard]] const boost::container::static_vector<IPC::BufferDescriptorABW, 16>& BufferDescriptorA() const {
        return buffer_a_descriptors;
    }

    [[nodiscard]] const boost::container::static_vector<IPC::BufferDescriptorABW, 16>& BufferDescriptorB() const {
        return buffer_b_descriptors;
    }

    [[nodiscard]] const boost::container::static_vector<IPC::BufferDescriptorC, 16>& BufferDescriptorC() const {
        return buffer_c_descriptors;
    }

    [[nodiscard]] const IPC::DomainMessageHeader& GetDomainMessageHeader() const {
        return domain_message_header.value();
    }

    [[nodiscard]] bool HasDomainMessageHeader() const {
        return domain_message_header.has_value();
    }

    [[nodiscard]] std::span<const u8> ReadBufferA(std::size_t buffer_index = 0) const;

    [[nodiscard]] std::span<const u8> ReadBufferX(std::size_t buffer_index = 0) const;

    [[nodiscard]] std::span<const u8> ReadBuffer(std::size_t buffer_index = 0) const;

    [[nodiscard]] std::vector<u8> ReadBufferCopy(std::size_t buffer_index = 0) const;

    std::size_t WriteBuffer(const void* buffer, std::size_t size,
                            std::size_t buffer_index = 0) const;

    std::size_t WriteBufferB(const void* buffer, std::size_t size,
                             std::size_t buffer_index = 0) const;

    std::size_t WriteBufferC(const void* buffer, std::size_t size,
                             std::size_t buffer_index = 0) const;

    template <typename T, typename = std::enable_if_t<!std::is_pointer_v<T>>>
    std::size_t WriteBuffer(const T& data, std::size_t buffer_index = 0) const {
        if constexpr (Common::IsContiguousContainer<T>) {
            using ContiguousType = typename T::value_type;
            static_assert(std::is_trivially_copyable_v<ContiguousType>,
                          "Container to WriteBuffer must contain trivially copyable objects");
            return WriteBuffer(std::data(data), std::size(data) * sizeof(ContiguousType),
                               buffer_index);
        } else {
            static_assert(std::is_trivially_copyable_v<T>, "T must be trivially copyable");
            return WriteBuffer(&data, sizeof(T), buffer_index);
        }
    }

    [[nodiscard]] std::size_t GetReadBufferSize(std::size_t buffer_index = 0) const;

    [[nodiscard]] std::size_t GetWriteBufferSize(std::size_t buffer_index = 0) const;

    template <typename T>
    [[nodiscard]] std::size_t GetReadBufferNumElements(std::size_t buffer_index = 0) const {
        return GetReadBufferSize(buffer_index) / sizeof(T);
    }

    template <typename T>
    [[nodiscard]] std::size_t GetWriteBufferNumElements(std::size_t buffer_index = 0) const {
        return GetWriteBufferSize(buffer_index) / sizeof(T);
    }

    [[nodiscard]] bool CanReadBuffer(std::size_t buffer_index = 0) const;

    [[nodiscard]] bool CanWriteBuffer(std::size_t buffer_index = 0) const;

    [[nodiscard]] Handle GetCopyHandle(std::size_t index) const noexcept {
        return index >= incoming_copy_handles.size() ? 0 : incoming_copy_handles[index];
    }

    [[nodiscard]] Handle GetMoveHandle(std::size_t index) const noexcept {
        return index >= incoming_move_handles.size() ? 0 : incoming_move_handles[index];
    }

    void AddMoveObject(Kernel::KAutoObject* object) {
        outgoing_move_objects.emplace_back(object);
    }

    void AddMoveInterface(SessionRequestHandlerPtr s);

    void AddCopyObject(Kernel::KAutoObject* object) {
        outgoing_copy_objects.emplace_back(object);
    }

    void AddDomainObject(SessionRequestHandlerPtr object) {
        outgoing_domain_objects.emplace_back(std::move(object));
    }

    template <typename T>
    std::shared_ptr<T> GetDomainHandler(std::size_t index) const {
        return std::static_pointer_cast<T>(GetManager()->DomainHandler(index).lock());
    }

    void SetSessionRequestManager(std::weak_ptr<SessionRequestManager> manager_) {
        manager = manager_;
    }

    [[nodiscard]] std::string Description() const;

    [[nodiscard]] Kernel::KThread& GetThread() {
        return *thread;
    }

    [[nodiscard]] Core::Memory::Memory& GetMemory() const {
        return memory;
    }

    template <typename T>
    Kernel::KScopedAutoObject<T> GetObjectFromHandle(u32 handle) {
        auto obj = client_handle_table->GetObjectForIpc(kernel, handle, thread);
        if (obj.IsNotNull())
            return {kernel, obj->DynamicCast<T*>()};
        return {kernel, nullptr};
    }

    [[nodiscard]] std::shared_ptr<SessionRequestManager> GetManager() const {
        return manager.lock();
    }

    bool GetIsDeferred() const {
        return is_deferred;
    }

    void SetIsDeferred(bool is_deferred_ = true) {
        is_deferred = is_deferred_;
    }

    void EnableReplay(std::span<const std::vector<u8>> buf_x,
                      std::span<const std::vector<u8>> buf_a, bool domain_request) {
        is_replay = true;
        replay_is_domain_request = domain_request;
        replay_buffer_x.assign(buf_x.begin(), buf_x.end());
        replay_buffer_a.assign(buf_a.begin(), buf_a.end());
    }

    [[nodiscard]] bool IsReplay() const noexcept {
        return is_replay;
    }

    [[nodiscard]] bool HasOutgoingObjects() const noexcept {
        return !outgoing_copy_objects.empty() || !outgoing_move_objects.empty() ||
               !outgoing_domain_objects.empty();
    }

    [[nodiscard]] const boost::container::static_vector<Handle, IPC::MAX_INCOMING_COPY_HANDLERS>&
    IncomingCopyHandles() const noexcept {
        return incoming_copy_handles;
    }

    [[nodiscard]] const boost::container::static_vector<Handle, IPC::MAX_INCOMING_MOVE_HANDLERS>&
    IncomingMoveHandles() const noexcept {
        return incoming_move_handles;
    }

    [[nodiscard]] const boost::container::static_vector<Kernel::KAutoObject*,
                                                        IPC::MAX_OUTGOING_COPY_OBJECTS>&
    OutgoingCopyObjects() const noexcept {
        return outgoing_copy_objects;
    }

    [[nodiscard]] const boost::container::static_vector<Kernel::KAutoObject*,
                                                        IPC::MAX_OUTGOING_MOVE_OBJECTS>&
    OutgoingMoveObjects() const noexcept {
        return outgoing_move_objects;
    }

    [[nodiscard]] boost::container::static_vector<SessionRequestHandlerPtr,
                                                  IPC::MAX_OUTGOING_DOMAIN_OBJECTS>&
    OutgoingDomainObjects() noexcept {
        return outgoing_domain_objects;
    }

    u64 GetDetOutputHash() const {
        return det_output_hash;
    }
    void ResetDetOutputHash() {
        det_output_hash = 0;
    }

private:
    friend struct IPC::ResponseBuilder;

    void ParseCommandBuffer(u32_le* src_cmdbuf, bool incoming);

    std::array<u32, IPC::COMMAND_BUFFER_LENGTH> cmd_buf;
    Kernel::KServerSession* server_session{};
    Kernel::KHandleTable* client_handle_table{};
    Kernel::KThread* thread{};

    boost::container::static_vector<IPC::BufferDescriptorX, IPC::MAX_BUFFER_DESCRIPTORS> buffer_x_descriptors;
    boost::container::static_vector<IPC::BufferDescriptorABW, IPC::MAX_BUFFER_DESCRIPTORS> buffer_a_descriptors;
    boost::container::static_vector<IPC::BufferDescriptorABW, IPC::MAX_BUFFER_DESCRIPTORS> buffer_b_descriptors;
    boost::container::static_vector<IPC::BufferDescriptorABW, IPC::MAX_BUFFER_DESCRIPTORS> buffer_w_descriptors;
    boost::container::static_vector<IPC::BufferDescriptorC, IPC::MAX_BUFFER_DESCRIPTORS> buffer_c_descriptors;
    boost::container::static_vector<Handle, IPC::MAX_INCOMING_MOVE_HANDLERS> incoming_move_handles;
    boost::container::static_vector<Handle, IPC::MAX_INCOMING_COPY_HANDLERS> incoming_copy_handles;
    boost::container::static_vector<Kernel::KAutoObject*, IPC::MAX_OUTGOING_MOVE_OBJECTS> outgoing_move_objects;
    boost::container::static_vector<Kernel::KAutoObject*, IPC::MAX_OUTGOING_COPY_OBJECTS> outgoing_copy_objects;
    boost::container::static_vector<SessionRequestHandlerPtr, IPC::MAX_OUTGOING_DOMAIN_OBJECTS> outgoing_domain_objects;

    mutable std::array<Common::ScratchBuffer<u8>, 3> read_buffer_data_a{};
    mutable std::array<Common::ScratchBuffer<u8>, 3> read_buffer_data_x{};
    mutable u64 det_output_hash{};

    void WriteGuestBuffer(Common::ProcessAddress address, const void* buffer,
                          std::size_t size) const;

    std::optional<IPC::CommandHeader> command_header;
    std::optional<IPC::HandleDescriptorHeader> handle_descriptor_header;
    std::optional<IPC::DataPayloadHeader> data_payload_header;
    std::optional<IPC::DomainMessageHeader> domain_message_header;
    std::weak_ptr<SessionRequestManager> manager{};
    Kernel::KernelCore& kernel;
    Core::Memory::Memory& memory;

    u64 pid{};
    u32_le command{};
    u32 write_size{};
    u32 data_payload_offset{};
    u32 handles_offset{};
    u32 domain_offset{};
    bool is_deferred = false;
    bool is_replay = false;
    bool replay_is_domain_request = false;
    std::vector<std::vector<u8>> replay_buffer_x;
    std::vector<std::vector<u8>> replay_buffer_a;
};

}
