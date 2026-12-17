// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2020 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <utility>

#include "common/common_types.h"
#include "core/hle/service/sockets/sockets.h"
#include "core/internal_network/network.h"

namespace Service::Sockets {

Errno Translate(Network::Errno value);

std::pair<s32, Errno> Translate(std::pair<s32, Network::Errno> value);

GetAddrInfoError Translate(Network::GetAddrInfoError value);

const char* Translate(GetAddrInfoError value);

Network::Domain Translate(Domain domain);

Domain Translate(Network::Domain domain);

Network::Type Translate(Type type);

Type Translate(Network::Type type);

Network::Protocol Translate(Protocol protocol);

Protocol Translate(Network::Protocol protocol);

Network::PollEvents Translate(PollEvents flags);

PollEvents Translate(Network::PollEvents flags);

Network::SockAddrIn Translate(SockAddrIn value);

SockAddrIn Translate(Network::SockAddrIn value);

Network::ShutdownHow Translate(ShutdownHow how);

}
