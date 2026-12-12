# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

if (NOT (LINUX OR (WIN32 AND MINGW)) OR ANDROID OR NOT ARCHITECTURE_x86_64 OR CMAKE_CROSSCOMPILING)
    message(FATAL_ERROR "ScarletNX currently requires a native x86-64 Linux or MinGW Windows build")
endif()

include(ExternalProject)
include(GNUInstallDirs)
find_package(Threads REQUIRED)
find_program(SCARLETNX_CLANG NAMES clang REQUIRED)
find_program(SCARLETNX_CLANGXX NAMES clang++ REQUIRED)
find_program(SCARLETNX_PATCH NAMES patch REQUIRED)
set(snx_prefix "${PROJECT_BINARY_DIR}/scarletnx")
set(snx_build "${snx_prefix}/build")
set(snx_source "${snx_prefix}/source")
set(snx_archive "${snx_build}/recompiler/${CMAKE_STATIC_LIBRARY_PREFIX}scarletnx-recompiler${CMAKE_STATIC_LIBRARY_SUFFIX}")
set(snx_patches
    recompiler-only.patch
    sail-build.patch
    sail-fastmem.patch
    sail-loader.patch
    sail-prune-helpers.patch
    sail-unit-cache.patch)
if (WIN32)
    list(APPEND snx_patches sail-win64.patch)
endif()
list(TRANSFORM snx_patches PREPEND "${PROJECT_SOURCE_DIR}/externals/scarletnx/")
set(snx_patch_commands)
foreach (patch IN LISTS snx_patches)
    list(APPEND snx_patch_commands COMMAND "${SCARLETNX_PATCH}" --batch --forward --fuzz=0 -p1 -i "${patch}")
endforeach()

# Only the CPU library uses Clang; the rest of Eglantine retains its selected compiler.
ExternalProject_Add(scarletnx-project
    PREFIX "${snx_prefix}"
    SOURCE_DIR "${snx_source}"
    BINARY_DIR "${snx_build}"
    DOWNLOAD_NAME scarletnx-e6ab9ea.tar.gz
    URL https://codeload.github.com/scarletnx/ScarletNX/tar.gz/e6ab9ea239be4070a7871ece3c77d02e238c6ca5
    URL_HASH SHA512=fd5be217be4cfc2f6c52c75b6cf9c2b66088d0ccd54a63cf5c1aa5ff63577affce2abf679856229743bd82f8453d34090cba38256c8fb671df0dfe58934a173d
    PATCH_COMMAND ${snx_patch_commands}
    CMAKE_GENERATOR "${CMAKE_GENERATOR}"
    CMAKE_ARGS
        -DCMAKE_BUILD_TYPE=Release
        -DCMAKE_C_COMPILER=${SCARLETNX_CLANG}
        -DCMAKE_CXX_COMPILER=${SCARLETNX_CLANGXX}
        -DSNX_SAIL_X64=ON
        -DSNX_BUILD_NX=OFF
        -DSNX_BUILD_GNUABI=OFF
        -DSNX_BUILD_3DS=OFF
        -DSNX_BUILD_VITA=OFF
        -DSNX_BUILD_AGB=OFF
        -DSNX_BUILD_NDS=OFF
        -DSNX_BUILD_ANDROID=OFF
        -DSNX_BUILD_GUI=OFF
        -DSNX_BUILD_TESTING=OFF
        -DSNX_DEPLOY=OFF
    BUILD_COMMAND "${CMAKE_COMMAND}" --build <BINARY_DIR> --config Release --parallel 2
                  --target scarletnx-recompiler
    BUILD_BYPRODUCTS "${snx_archive}"
    INSTALL_COMMAND "")
# Re-extract before applying an updated patch to avoid patching an already modified tree.
ExternalProject_Add_StepDependencies(scarletnx-project download ${snx_patches})

if (WIN32)
    set(snx_system_libs advapi32)
else()
    set(snx_system_libs ${CMAKE_DL_LIBS} m)
endif()

add_library(ScarletNX::recompiler STATIC IMPORTED GLOBAL)
set_target_properties(ScarletNX::recompiler PROPERTIES
    IMPORTED_LOCATION "${snx_archive}"
    INTERFACE_LINK_LIBRARIES "Threads::Threads;${snx_system_libs}")
add_dependencies(ScarletNX::recompiler scarletnx-project)

set(SCARLETNX_INCLUDE_DIRS "${snx_build}/recompiler/include;${snx_source}/src")
install(FILES "${snx_source}/LICENSE" DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/eglantine/scarletnx")
