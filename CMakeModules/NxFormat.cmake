# SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

# nxformat (https://github.com/fab918/nxformat) reads and writes .nx game
# archives. The core uses its header-only C++ reader, vendored in
# externals/nxformat. The Qt frontend's NX converter calls its C library to
# convert games to .nx and to edit them. The pinned release of that library is
# downloaded and checked here; EGLANTINE_NXFORMAT_ROOT may instead point at an
# unpacked release, such as a local build packed by nxformat's
# tools/package_release.py. When neither is available, the frontend is built
# without the converter.
#
# The static library is linked into the executable, so there is no shared
# library to ship: a missing one stopped Eglantine from starting. Its variant
# without Zstandard is used, so the converter runs on Eglantine's own bundled zstd
# and the executable holds a single copy of it.
#
# MinGW cannot link the Windows release, which is built with MSVC (__chkstk,
# _fltused). MinGW builds load nxformat.dll at run time instead
# (src/yuzu/nx_tools_loader.cpp): the DLL is copied next to the executable, and
# Eglantine still starts without it.
#
# Defines the eglantine_nxformat target when the converter is built, and
# EGLANTINE_NXFORMAT_DLL for MinGW builds.
set(EGLANTINE_NXFORMAT_ROOT "" CACHE PATH "Unpacked nxformat release (empty: download the pinned one)")

function(eglantine_find_nxformat)
    set(version 1.0.4)
    set(tag V1.0.4)
    set(root "${EGLANTINE_NXFORMAT_ROOT}")
    if (NOT root)
        if (WIN32 AND ARCHITECTURE_x86_64)
            set(platform windows-x64)
            set(sha256 198ec14d236d7219fcab0a46ebe1a118f945917e142b51c995da5d1f4809053f)
        elseif (APPLE)
            set(platform macos-universal)
            set(sha256 a91cd724702d052ff210b3126d9e05ca782660e65671774d932939b37f84ae57)
        elseif (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND ARCHITECTURE_x86_64)
            set(platform linux-x64)
            set(sha256 e38ccad66cb6d1a64b2cf7042fecf4e4a6d74946580c87c0c13cf52f9ea03377)
        elseif (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND ARCHITECTURE_arm64)
            set(platform linux-arm64)
            set(sha256 843c7f401f5d62a740ed9b9d7dd42f51adcc0f5f176e98c4510da2a22daf8352)
        else()
            message(WARNING "NX converter disabled: nxformat has no prebuilt library for this platform. "
                            "Set EGLANTINE_NXFORMAT_ROOT to an unpacked nxformat release to build it. "
                            "Loading .nx games is not affected.")
            return()
        endif()
        if (WIN32)
            set(ext zip)
        else()
            set(ext tar.gz)
        endif()
        set(name "nxformat-${version}-${platform}")
        set(root "${CMAKE_BINARY_DIR}/externals/${name}")
        if (NOT EXISTS "${root}/lib/cmake/nxformat/nxformatConfig.cmake")
            set(url "https://github.com/fab918/nxformat/releases/download/${tag}/${name}.${ext}")
            set(archive "${CMAKE_BINARY_DIR}/externals/${name}.${ext}")
            # The hash is checked here rather than by file(DOWNLOAD), which reports a failed
            # download as a configure error.
            file(DOWNLOAD "${url}" "${archive}" TLS_VERIFY ON STATUS status)
            list(GET status 0 code)
            if (code EQUAL 0)
                file(SHA256 "${archive}" actual)
                if (NOT actual STREQUAL sha256)
                    set(code 1)
                    set(status "${code};SHA-256 ${actual} does not match the pinned ${sha256}")
                endif()
            endif()
            if (NOT code EQUAL 0)
                list(GET status 1 reason)
                file(REMOVE "${archive}")
                message(WARNING "NX converter disabled: could not download ${url} (${reason}). "
                                "Reconfigure with network access, or set EGLANTINE_NXFORMAT_ROOT to an "
                                "unpacked nxformat release, to build it. Loading .nx games is not affected.")
                return()
            endif()
            file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${root}")
        endif()
    endif()

    find_package(nxformat ${version} REQUIRED CONFIG PATHS "${root}/lib/cmake/nxformat" NO_DEFAULT_PATH)
    add_library(eglantine_nxformat INTERFACE)
    if (MINGW)
        if (NOT NXFORMAT_RUNTIME)
            message(FATAL_ERROR "nxformat at ${root} has no nxformat.dll to load at run time")
        endif()
        target_include_directories(eglantine_nxformat INTERFACE "${root}/include")
        target_compile_definitions(eglantine_nxformat INTERFACE
            NXFORMAT_STATIC
            EGLANTINE_NXFORMAT_DYNAMIC)
        set(EGLANTINE_NXFORMAT_DLL "${NXFORMAT_RUNTIME}"
            CACHE INTERNAL "nxformat.dll loaded by MinGW builds")
    else()
        set_target_properties(nxformat::static_nozstd PROPERTIES IMPORTED_GLOBAL TRUE)
        set_property(TARGET nxformat::static_nozstd APPEND PROPERTY INTERFACE_LINK_LIBRARIES zstd::zstd)
        if (MSVC)
            # The library is built against the release DLL runtime (/MD); Debug builds use /MDd.
            set_property(TARGET nxformat::static_nozstd APPEND PROPERTY INTERFACE_LINK_OPTIONS
                "$<$<CONFIG:Debug>:/NODEFAULTLIB:msvcrt>")
        endif()
        target_link_libraries(eglantine_nxformat INTERFACE nxformat::static_nozstd)
    endif()
    message(STATUS "nxformat ${nxformat_VERSION}: ${root}")
endfunction()

if (ENABLE_QT)
    eglantine_find_nxformat()
endif()
