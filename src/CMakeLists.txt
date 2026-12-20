# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

# SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

# SPDX-FileCopyrightText: 2018 yuzu Emulator Project
# SPDX-License-Identifier: GPL-2.0-or-later

include_directories(.)

if((ARCHITECTURE_x86_64 OR ARCHITECTURE_arm64 OR ARCHITECTURE_riscv64 OR ARCHITECTURE_loongarch64) AND NOT YUZU_STATIC_ROOM)
    add_subdirectory(dynarmic)
    add_library(dynarmic::dynarmic ALIAS dynarmic)
endif()

set_property(DIRECTORY APPEND PROPERTY
    COMPILE_DEFINITIONS $<$<CONFIG:Debug>:_DEBUG> $<$<NOT:$<CONFIG:Debug>>:NDEBUG>)

if(YUZU_STATIC_BUILD)
    add_compile_definitions(QT_STATICPLUGIN)
endif()


if(YUZU_LEGACY)
    message(WARNING "Making legacy build. Performance may suffer.")
    add_compile_definitions(YUZU_LEGACY)
endif()

if(GENSHIN_SPOOF)
    message(WARNING "Making Genshin spoof build")
    add_compile_definitions(GENSHIN_SPOOF)
endif()

if(NOT BUILD_ID)
    if(ARCHITECTURE_x86_64)
        set(BUILD_ID amd64)
    elseif(ARCHITECTURE_arm64)
        if(WIN32)
            set(BUILD_ID arm64)
        else()
            set(BUILD_ID aarch64)
        endif()
    else()
        set(BUILD_ID "${ARCHITECTURE}")
    endif()
endif()

add_compile_definitions(BUILD_ID="${BUILD_ID}")

if(MSVC)
    add_compile_definitions(NOMINMAX)
endif()

if(MSVC AND NOT CXX_CLANG)
    set(CMAKE_CONFIGURATION_TYPES Debug Release CACHE STRING "" FORCE)

    add_compile_definitions(_CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE _SCL_SECURE_NO_WARNINGS)

    add_compile_definitions(WIN32_LEAN_AND_MEAN)

    add_compile_definitions(UNICODE _UNICODE)

    add_compile_options(
        /MP
        /Zm200
        /Zo
        /permissive-
        /EHsc
        /std:c++20
        /utf-8
        /volatile:iso
        /Zc:externConstexpr
        /Zc:inline
        /Zc:preprocessor
        /Zc:throwingNew
        /GT

        /external:anglebrackets
        /external:W0

        /we4062
        /we4189
        /we4265
        /we4388
        /we4389
        /we4456
        /we4457
        /we4458
        /we4459
        /w45505
        /we4547
        /we4549
        /we4555
        /we4826
        /we5038
        /we5233
        /we5245

        /wd4100
        /wd4324
        /wd4201
        /wd4702

        $<$<CONFIG:Release>:/GS->
        /Gy
        /GR-
    )

    if(NOT CXX_CLANG)
        add_compile_options(
            /W4
            /WX-
        )
    endif()

    if(ARCHITECTURE_x86_64)
        add_compile_options(/QIntel-jcc-erratum)
    endif()

    set(CMAKE_EXE_LINKER_FLAGS_DEBUG "/DEBUG /MANIFEST:NO" CACHE STRING "" FORCE)
    set(CMAKE_EXE_LINKER_FLAGS_RELEASE "/DEBUG /MANIFEST:NO /INCREMENTAL:NO /OPT:REF,ICF" CACHE STRING "" FORCE)
else()
    if(NOT MSVC)
        add_compile_options(
            $<$<COMPILE_LANGUAGE:C,CXX>:-fwrapv>
            $<$<COMPILE_LANGUAGE:C,CXX>:-pipe>
            $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>)
    else()
        add_compile_definitions(_CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE _SCL_SECURE_NO_WARNINGS
                                WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
        add_compile_options(
            $<$<COMPILE_LANGUAGE:C,CXX>:/clang:-fwrapv>
            $<$<COMPILE_LANGUAGE:C,CXX>:/utf-8>
            $<$<COMPILE_LANGUAGE:C,CXX>:/Gy>
            $<$<COMPILE_LANGUAGE:CXX>:/GR->
            $<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/GS->)
        set(CMAKE_EXE_LINKER_FLAGS_RELEASE "/DEBUG /MANIFEST:NO /INCREMENTAL:NO /OPT:REF,ICF" CACHE STRING "" FORCE)
    endif()

    if(ENABLE_WERROR)
        add_compile_options(
            $<$<COMPILE_LANGUAGE:C,CXX>:-Werror=all>
            $<$<COMPILE_LANGUAGE:C,CXX>:-Werror=extra>
            $<$<COMPILE_LANGUAGE:C,CXX>:-Werror=missing-declarations>
            $<$<COMPILE_LANGUAGE:C,CXX>:-Werror=shadow>
            $<$<COMPILE_LANGUAGE:C,CXX>:-Werror=unused>)
    else()
        add_compile_options(
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wall>
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wextra>
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wmissing-declarations>
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wshadow>
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wunused>
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-error-all>)
    endif()
    add_compile_options(
        $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-attributes>
        $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-invalid-offsetof>
        $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-unused-parameter>
        $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-missing-field-initializers>)

    if(ENABLE_WERROR)
        add_compile_options(
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-error=unused>
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-error=unused-function>
        )
    endif()

    if(CXX_CLANG OR CXX_ICC OR CXX_APPLE)
        if(NOT MSVC)
            add_compile_options(
                $<$<COMPILE_LANGUAGE:C,CXX>:-Wshadow-uncaptured-local>
                $<$<COMPILE_LANGUAGE:C,CXX>:-Wimplicit-fallthrough>
                $<$<COMPILE_LANGUAGE:C,CXX>:-Wtype-limits>)
        endif()
        add_compile_options(
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-braced-scalar-init>
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-unused-private-field>
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-nullability-completeness>)
    endif()

    if(ARCHITECTURE_x86_64)
        add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-mcx16>)
        if(LINUX OR FREEBSD)
            add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-mtls-dialect=gnu2>)
        endif()
    endif()

    if(APPLE AND CXX_CLANG)
        add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-stdlib=libc++>)
    endif()

    if(CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL "11" AND CXX_GCC)
        add_compile_options(
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-array-bounds>
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-stringop-overread>
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-stringop-overflow>)
    endif()
    if(CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL "13" AND CXX_GCC)
        add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-fno-unswitch-loops>)
    endif()

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR MINGW)
        add_compile_definitions(_FILE_OFFSET_BITS=64)
    endif()

    if(YUZU_STATIC_BUILD AND NOT APPLE AND NOT MSVC)
        add_compile_options(-static)

        add_link_options(-Wl,-Bstatic -static -lpthread)
        add_link_options(-static-libgcc -static-libstdc++)
    endif()

    if(MINGW)
        add_compile_definitions(MINGW_HAS_SECURE_API)

        if(WIN32 AND ARCHITECTURE_x86_64)
            add_compile_options("-msse4.1")
        endif()
    endif()

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR MINGW)
        set(CMAKE_C_ARCHIVE_CREATE "<CMAKE_AR> qcTP <TARGET> <LINK_FLAGS> <OBJECTS>")
        set(CMAKE_C_ARCHIVE_APPEND "<CMAKE_AR> qTP  <TARGET> <LINK_FLAGS> <OBJECTS>")
        set(CMAKE_CXX_ARCHIVE_CREATE "<CMAKE_AR> qcTP <TARGET> <LINK_FLAGS> <OBJECTS>")
        set(CMAKE_CXX_ARCHIVE_APPEND "<CMAKE_AR> qTP  <TARGET> <LINK_FLAGS> <OBJECTS>")
    endif()
endif()

add_subdirectory(common)
add_subdirectory(network)

if(YUZU_ROOM)
    add_subdirectory(dedicated_room)
endif()

if(YUZU_ROOM_STANDALONE)
    add_subdirectory(yuzu_room_standalone)
    set_target_properties(yuzu-room PROPERTIES OUTPUT_NAME "eden-room")
endif()

if(YUZU_STATIC_ROOM)
    return()
endif()

add_subdirectory(core)
add_subdirectory(audio_core)
add_subdirectory(video_core)
add_subdirectory(hid_core)
add_subdirectory(input_common)
add_subdirectory(frontend_common)
add_subdirectory(shader_recompiler)

if (ENABLE_MCP_SERVER)
    add_subdirectory(mcp)
endif()

if (YUZU_TESTS)
    add_subdirectory(tests)
endif()

if(YUZU_CMD)
    add_subdirectory(yuzu_cmd)
    set_target_properties(yuzu-cmd PROPERTIES OUTPUT_NAME "eden-cli")
endif()

if(ENABLE_QT)
    add_subdirectory(qt_common)
    add_subdirectory(yuzu)
    if (WIN32 AND ENABLE_UPDATE_CHECKER)
        add_subdirectory(updater)
    endif()
endif()

if(ENABLE_WEB_SERVICE)
    add_subdirectory(web_service)
endif()

if(ANDROID)
    add_subdirectory(android/app/src/main/jni)
    target_include_directories(yuzu-android PRIVATE android/app/src/main)
endif()

include(GenerateDepHashes)
