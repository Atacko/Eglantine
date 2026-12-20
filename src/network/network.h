// SPDX-FileCopyrightText: Copyright 2025 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: Copyright 2017 Citra Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <memory>
#include "network/room.h"
#include "network/room_member.h"

namespace Network {

bool Init();

std::weak_ptr<Room> GetRoom();

std::weak_ptr<RoomMember> GetRoomMember();

void Shutdown();

}
