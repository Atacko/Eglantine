// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <variant>
#include <vector>

#include "common/common_types.h"
#include "common/socket_types.h"
#include "core/hle/service/service.h"
#include "core/hle/service/sockets/sockets.h"
#include "network/network.h"

namespace Core {
class System;
}

namespace Service {
class ServerManager;
}

namespace Network {
class SocketBase;
class Socket;
}

namespace Service::Sockets {

class BSD_USA final : public ServiceFramework<BSD_USA> {
public:
    class SelectNotifier;

    static std::shared_ptr<SelectNotifier> CreateSelectNotifier(Core::System& system,
                                                                ServerManager& server_manager);

    explicit BSD_USA(Core::System& system_, const char* name, bool is_user,
                     std::shared_ptr<SelectNotifier> select_notifier);
    ~BSD_USA() override;

    std::variant<s32, Errno> DuplicateSocketImpl(s32 fd);
    Errno CloseImpl(s32 fd);
    std::optional<std::shared_ptr<Network::SocketBase>> GetSocket(s32 fd);

private:
    static constexpr size_t MAX_FD = 128;
    static constexpr size_t MAX_ROOM_PACKET_SIZE = 0x10000;

    struct EventFdState;

    struct FileDescriptor {
        std::shared_ptr<Network::SocketBase> socket;
        std::shared_ptr<EventFdState> event_fd;
        s32 flags = 0;
        bool is_connection_based = false;
        Domain domain{};
        Type type{};
        Protocol protocol{};
        bool socket_closed = false;
        u32 receive_timeout = 0;
        u32 send_timeout = 0;
        bool reuse_addr = false;
        bool reuse_port = false;
        bool broadcast = false;
    };

    struct SelectRequest;
    struct SelectWait;

    struct AcceptWork {
        void Execute(BSD_USA* bsd);
        void Response(HLERequestContext& ctx);

        s32 fd;
        std::vector<u8> write_buffer;
        s32 ret{};
        Errno bsd_errno{};
    };

    struct ConnectWork {
        void Execute(BSD_USA* bsd);
        void Response(HLERequestContext& ctx);

        s32 fd;
        std::span<const u8> addr;
        Errno bsd_errno{};
    };

    struct RecvWork {
        void Execute(BSD_USA* bsd);
        void Response(HLERequestContext& ctx);

        s32 fd;
        u32 flags;
        std::vector<u8> message;
        s32 ret{};
        Errno bsd_errno{};
    };

    struct RecvFromWork {
        void Execute(BSD_USA* bsd);
        void Response(HLERequestContext& ctx);

        s32 fd;
        u32 flags;
        std::vector<u8> message;
        std::vector<u8> addr;
        s32 ret{};
        Errno bsd_errno{};
    };

    struct SendWork {
        void Execute(BSD_USA* bsd);
        void Response(HLERequestContext& ctx);

        s32 fd;
        u32 flags;
        std::span<const u8> message;
        s32 ret{};
        Errno bsd_errno{};
    };

    struct SendToWork {
        void Execute(BSD_USA* bsd);
        void Response(HLERequestContext& ctx);

        s32 fd;
        u32 flags;
        std::span<const u8> message;
        std::span<const u8> addr;
        s32 ret{};
        Errno bsd_errno{};
    };

    void RegisterClient(HLERequestContext& ctx);
    void StartMonitoring(HLERequestContext& ctx);
    void Socket(HLERequestContext& ctx);
    void SocketExempt(HLERequestContext& ctx);
    void Select(HLERequestContext& ctx);
    void Poll(HLERequestContext& ctx);
    void Accept(HLERequestContext& ctx);
    void Bind(HLERequestContext& ctx);
    void Connect(HLERequestContext& ctx);
    void GetPeerName(HLERequestContext& ctx);
    void GetSockName(HLERequestContext& ctx);
    void GetSockOpt(HLERequestContext& ctx);
    void Listen(HLERequestContext& ctx);
    void Fcntl(HLERequestContext& ctx);
    void SetSockOpt(HLERequestContext& ctx);
    void Shutdown(HLERequestContext& ctx);
    void Recv(HLERequestContext& ctx);
    void RecvFrom(HLERequestContext& ctx);
    void Send(HLERequestContext& ctx);
    void SendTo(HLERequestContext& ctx);
    void RecvMMsg(HLERequestContext& ctx);
    void SendMMsg(HLERequestContext& ctx);
    void Write(HLERequestContext& ctx);
    void Read(HLERequestContext& ctx);
    void Close(HLERequestContext& ctx);
    void DuplicateSocket(HLERequestContext& ctx);
    void EventFd(HLERequestContext& ctx);

    template <typename Work>
    void ExecuteWork(HLERequestContext& ctx, Work work);

    std::pair<s32, Errno> SocketImpl(Domain domain, Type type, Protocol protocol);
    std::optional<std::pair<s32, Errno>> PollImpl(HLERequestContext& ctx,
                                                  std::vector<u8>& write_buffer, s32 nfds,
                                                  s32 timeout);
    std::optional<std::pair<s32, Errno>> SelectImpl(const SelectRequest& request,
                                                    std::array<std::vector<u8>, 3>& ready_sets,
                                                    SelectWait& wait);
    std::pair<s32, Errno> AcceptImpl(s32 fd, std::vector<u8>& write_buffer);
    Errno BindImpl(s32 fd, std::span<const u8> addr);
    Errno ConnectImpl(s32 fd, std::span<const u8> addr);
    Errno GetPeerNameImpl(s32 fd, std::vector<u8>& write_buffer);
    Errno GetSockNameImpl(s32 fd, std::vector<u8>& write_buffer);
    Errno ListenImpl(s32 fd, s32 backlog);
    std::pair<s32, Errno> FcntlImpl(s32 fd, FcntlCmd cmd, s32 arg);
    Errno GetSockOptImpl(s32 fd, u32 level, OptName optname, std::vector<u8>& optval);
    Errno SetSockOptImpl(s32 fd, u32 level, OptName optname, std::span<const u8> optval);
    Errno ShutdownImpl(s32 fd, s32 how);
    std::pair<s32, Errno> RecvImpl(s32 fd, u32 flags, std::vector<u8>& message);
    std::pair<s32, Errno> RecvFromImpl(s32 fd, u32 flags, std::vector<u8>& message,
                                       std::vector<u8>& addr);
    std::pair<s32, Errno> SendImpl(s32 fd, u32 flags, std::span<const u8> message);
    std::pair<s32, Errno> SendToImpl(s32 fd, u32 flags, std::span<const u8> message,
                                     std::span<const u8> addr);
    std::optional<std::pair<s32, Errno>> RecvMMsgImpl(HLERequestContext& ctx, s32 fd, u32 vlen,
                                                      u32 flags, s64 timeout_seconds,
                                                      s64 timeout_nanoseconds,
                                                      std::vector<u8>& messages);
    std::optional<std::pair<s32, Errno>> SendMMsgImpl(HLERequestContext& ctx, s32 fd, u32 vlen,
                                                      u32 flags, std::vector<u8>& messages);
    std::optional<std::pair<s32, Errno>> ReadImpl(HLERequestContext& ctx, s32 fd,
                                                  std::vector<u8>& message);
    std::optional<std::pair<s32, Errno>> WriteImpl(HLERequestContext& ctx, s32 fd,
                                                   std::span<const u8> message);
    template <typename Operation>
    std::optional<std::pair<s32, Errno>> EventFdIoImpl(HLERequestContext& ctx, s32 fd,
                                                       const FileDescriptor& descriptor,
                                                       u64 generation, Operation operation);
    std::pair<s32, Errno> EventFdImpl(u64 initval, u32 flags);

    s32 FindFreeFileDescriptorHandle() noexcept;
    bool IsFileDescriptorValid(s32 fd) const noexcept;
    static const FileDescriptor* FindOpenDescriptor(s32 fd) noexcept;
    std::optional<FileDescriptor> CopyFileDescriptor(s32 fd, u64* generation = nullptr);
    std::optional<FileDescriptor> CopyDescriptor(s32 fd);
    static bool IsBlocking(s32 fd, const FileDescriptor& descriptor);
    bool DeferSocketWait(HLERequestContext& ctx, s32 fd, const FileDescriptor& descriptor,
                         u64 generation, bool send, SelectRequest& request);

    void BuildErrnoResponse(HLERequestContext& ctx, Errno bsd_errno) const noexcept;

    static inline std::array<std::optional<FileDescriptor>, MAX_FD> file_descriptors{};
    static inline std::array<u64, MAX_FD> file_descriptor_generations{};
    static inline std::mutex file_descriptors_mutex;

    std::shared_ptr<SelectNotifier> select_notifier;

    static bool OnProxyPacketReceived(const Network::ProxyPacket& packet);

    static inline Network::RoomMember::CallbackHandle<Network::ProxyPacket> proxy_packet_received;
    static inline std::mutex proxy_binding_mutex;
    static inline size_t proxy_binding_count = 0;

protected:
    std::unique_lock<std::mutex> LockService() noexcept override;
    bool is_user = false;
};

class BSDCFG final : public ServiceFramework<BSDCFG> {
public:
    explicit BSDCFG(Core::System& system_, const char *name);
    ~BSDCFG() override;
};

class BSD_NU final : public ServiceFramework<BSD_NU> {
public:
    explicit BSD_NU(Core::System& system_);
    ~BSD_NU() override;
};

}
