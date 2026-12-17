// SPDX-FileCopyrightText: Copyright 2025 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2017 Citra Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "common/announce_multiplayer_room.h"
#include "common/common_types.h"
#include "common/socket_types.h"
#include "network/room.h"

namespace Network {

using AnnounceMultiplayerRoom::GameInfo;
using AnnounceMultiplayerRoom::RoomInformation;

enum class LDNPacketType : u8 {
    Scan,
    ScanResp,
    Connect,
    SyncNetwork,
    Disconnect,
    DestroyNetwork,
};

struct LDNPacket {
    LDNPacketType type;
    IPv4Address local_ip;
    IPv4Address remote_ip;
    bool broadcast;
    std::vector<u8> data;
};

struct ProxyPacket {
    SockAddrIn local_endpoint;
    SockAddrIn remote_endpoint;
    Protocol protocol;
    bool broadcast;
    std::vector<u8> data;
};

struct ChatEntry {
    std::string nickname;
    std::string username;
    std::string message;
};

struct StatusMessageEntry {
    StatusMessageTypes type{};
    std::string nickname;
    std::string username;
};

class RoomMember final {
public:
    enum class State : u8 {
        Uninitialized,
        Idle,
        Joining,
        Joined,
        Moderator,
    };

    enum class Error : u8 {
        LostConnection,
        HostKicked,

        UnknownError,
        NameCollision,
        IpCollision,
        WrongVersion,
        WrongPassword,
        CouldNotConnect,
        RoomIsFull,
        HostBanned,

        PermissionDenied,
        NoSuchUser,
    };

    struct MemberInformation {
        std::string nickname;
        std::string username;
        std::string display_name;
        std::string avatar_url;
        GameInfo game_info;
        IPv4Address fake_ip;
    };
    using MemberList = std::vector<MemberInformation>;

    template <typename T>
    using CallbackHandle = std::shared_ptr<std::function<void(const T&)>>;

    template <typename T>
    void Unbind(CallbackHandle<T> handle);

    RoomMember();
    ~RoomMember();

    State GetState() const;

    const MemberList& GetMemberInformation() const;

    const std::string& GetNickname() const;

    const std::string& GetUsername() const;

    const IPv4Address& GetFakeIpAddress() const;

    RoomInformation GetRoomInformation() const;

    bool IsConnected() const;

    void Join(const std::string& nickname, const char* server_addr = "127.0.0.1",
              u16 server_port = DefaultRoomPort, u16 client_port = 0,
              const IPv4Address& preferred_fake_ip = NoPreferredIP,
              const std::string& password = "", const std::string& token = "");

    void SendProxyPacket(const ProxyPacket& packet);

    void SendLdnPacket(const LDNPacket& packet);

    void SendChatMessage(const std::string& message);

    void SendGameInfo(const GameInfo& game_info);

    void SendModerationRequest(RoomMessageTypes type, const std::string& nickname);

    void RequestBanList();

    CallbackHandle<State> BindOnStateChanged(std::function<void(const State&)> callback);

    CallbackHandle<Error> BindOnError(std::function<void(const Error&)> callback);

    CallbackHandle<ProxyPacket> BindOnProxyPacketReceived(
        std::function<void(const ProxyPacket&)> callback);

    CallbackHandle<LDNPacket> BindOnLdnPacketReceived(
        std::function<void(const LDNPacket&)> callback);

    CallbackHandle<RoomInformation> BindOnRoomInformationChanged(
        std::function<void(const RoomInformation&)> callback);

    CallbackHandle<ChatEntry> BindOnChatMessageReceived(
        std::function<void(const ChatEntry&)> callback);

    CallbackHandle<StatusMessageEntry> BindOnStatusMessageReceived(
        std::function<void(const StatusMessageEntry&)> callback);

    CallbackHandle<Room::BanList> BindOnBanListReceived(
        std::function<void(const Room::BanList&)> callback);

    void Leave();

private:
    class RoomMemberImpl;
    std::unique_ptr<RoomMemberImpl> room_member_impl;
};

inline const char* GetStateStr(const RoomMember::State& s) {
    switch (s) {
    case RoomMember::State::Uninitialized:
        return "Uninitialized";
    case RoomMember::State::Idle:
        return "Idle";
    case RoomMember::State::Joining:
        return "Joining";
    case RoomMember::State::Joined:
        return "Joined";
    case RoomMember::State::Moderator:
        return "Moderator";
    }
    return "Unknown";
}

inline const char* GetErrorStr(const RoomMember::Error& e) {
    switch (e) {
    case RoomMember::Error::LostConnection:
        return "LostConnection";
    case RoomMember::Error::HostKicked:
        return "HostKicked";
    case RoomMember::Error::UnknownError:
        return "UnknownError";
    case RoomMember::Error::NameCollision:
        return "NameCollision";
    case RoomMember::Error::IpCollision:
        return "IpCollision";
    case RoomMember::Error::WrongVersion:
        return "WrongVersion";
    case RoomMember::Error::WrongPassword:
        return "WrongPassword";
    case RoomMember::Error::CouldNotConnect:
        return "CouldNotConnect";
    case RoomMember::Error::RoomIsFull:
        return "RoomIsFull";
    case RoomMember::Error::HostBanned:
        return "HostBanned";
    case RoomMember::Error::PermissionDenied:
        return "PermissionDenied";
    case RoomMember::Error::NoSuchUser:
        return "NoSuchUser";
    default:
        return "Unknown";
    }
}

}
