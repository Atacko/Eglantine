# SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

# SPDX-FileCopyrightText: 2022 yuzu Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

add_library(network STATIC
    announce_multiplayer_session.cpp
    announce_multiplayer_session.h
    network.cpp
    network.h
    packet.cpp
    packet.h
    room.cpp
    room.h
    room_member.cpp
    room_member.h
    verify_user.cpp
    verify_user.h
)

if (NOT MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$")
    target_compile_options(network PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>)
endif()

create_target_directory_groups(network)

target_link_libraries(network PRIVATE common enet::enet Boost::headers)
if (ENABLE_WEB_SERVICE)
    target_compile_definitions(network PRIVATE ENABLE_WEB_SERVICE)
    target_link_libraries(network PRIVATE web_service)
endif()

if (SOLARIS)
    target_link_libraries(network PRIVATE socket nsl)
endif()
