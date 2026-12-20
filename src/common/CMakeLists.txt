# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

# SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

# SPDX-FileCopyrightText: 2018 yuzu Emulator Project SPDX-License-Identifier:

if(DEFINED ENV{AZURECIREPO})
    set(BUILD_REPOSITORY $ENV{AZURECIREPO})
endif()
if(DEFINED ENV{TITLEBARFORMATIDLE})
    set(TITLE_BAR_FORMAT_IDLE $ENV{TITLEBARFORMATIDLE})
endif()
if(DEFINED ENV{TITLEBARFORMATRUNNING})
    set(TITLE_BAR_FORMAT_RUNNING $ENV{TITLEBARFORMATRUNNING})
endif()
if(DEFINED ENV{DISPLAYVERSION})
    set(DISPLAY_VERSION $ENV{DISPLAYVERSION})
endif()

set(EGLANTINE_DISPLAY_VERSION "")
if(EXISTS "${CMAKE_SOURCE_DIR}/GIT-DISPLAY")
    file(READ "${CMAKE_SOURCE_DIR}/GIT-DISPLAY" EGLANTINE_DISPLAY_VERSION)
    string(STRIP "${EGLANTINE_DISPLAY_VERSION}" EGLANTINE_DISPLAY_VERSION)
elseif(DEFINED ENV{DISPLAYVERSION})
    set(EGLANTINE_DISPLAY_VERSION $ENV{DISPLAYVERSION})
endif()

set(EGLANTINE_BUILD_FLAVOUR "")
if(DEFINED ENV{EGLANTINE_FLAVOUR})
    set(EGLANTINE_BUILD_FLAVOUR $ENV{EGLANTINE_FLAVOUR})
endif()

foreach(_var EGLANTINE_DISPLAY_VERSION EGLANTINE_BUILD_FLAVOUR)
    if(${_var})
        string(REPLACE "\\" "\\\\" ${_var} "${${_var}}")
        string(REPLACE "\"" "\\\"" ${_var} "${${_var}}")
    endif()
endforeach()

include(GenerateSCMRev)

add_library(common_exception_boundary OBJECT
    exception_boundary.cpp
    exception_boundary.h
    net/http_transport.cpp
    net/update_metadata.cpp)
target_link_libraries(common_exception_boundary PRIVATE
    fmt::fmt httplib::httplib nlohmann_json::nlohmann_json OpenSSL::SSL)
if (BOOST_NO_HEADERS)
    target_link_libraries(common_exception_boundary PRIVATE Boost::algorithm)
else()
    target_link_libraries(common_exception_boundary PRIVATE Boost::headers)
endif()

add_library(
    common STATIC
    address_space.cpp
    address_space.h
    algorithm.h
    alignment.h
    announce_multiplayer_room.h
    assert.cpp
    assert.h
    boot_counter.h
    atomic_ops.h
    bit_field.h
    bit_util.h
    bounded_threadsafe_queue.h
    progress_counter.h
    cityhash.cpp
    cityhash.h
    common_funcs.h
    common_types.h
    cpu_layout.h
    concepts.h
    container_hash.h
    demangle.cpp
    demangle.h
    device_power_state.cpp
    device_power_state.h
    div_ceil.h
    dynamic_library.cpp
    dynamic_library.h
    elf.h
    error.cpp
    error.h
    event_wait.h
    fiber.cpp
    fiber.h
    fixed_point.h
    free_region_manager.h
    fs/file.cpp
    fs/file.h
    fs/fs.cpp
    fs/fs.h
    fs/fs_paths.h
    fs/fs_types.h
    fs/fs_util.cpp
    fs/fs_util.h
    fs/path_util.cpp
    fs/path_util.h
    hash.h
    heap_tracker.cpp
    heap_tracker.h
    hex_util.cpp
    hex_util.h
    host_memory.cpp
    host_memory.h
    input.h
    intrusive_red_black_tree.h
    literals.h
    log_ring.h
    logging.cpp
    logging.h
    lz4_compression.cpp
    lz4_compression.h
    math_util.h
    memory_detect.cpp
    memory_detect.h
    multi_level_page_table.cpp
    multi_level_page_table.h
    nx2_sampler.cpp
    nx2_sampler.h
    overflow.h
    page_table.cpp
    page_table.h
    param_package.cpp
    param_package.h
    parent_of_member.h
    point.h
    range_map.h
    range_mutex.h
    range_sets.h
    range_sets.inc
    ring_buffer.h
    ${CMAKE_CURRENT_BINARY_DIR}/scm_rev.cpp
    scm_rev.h
    scope_exit.h
    spin_recursive_mutex.h
    scratch_buffer.h
    settings.cpp
    settings.h
    settings_common.cpp
    settings_common.h
    settings_enums.h
    settings_input.cpp
    settings_input.h
    settings_setting.h
    settings_restart.cpp
    settings_restart.h
    vtx_hle_settings.cpp
    vtx_hle_settings.h
    frame_stats.cpp
    frame_stats.h
    diag_request.cpp
    diag_request.h
    diag_image.cpp
    diag_image.h
    hdr.cpp
    hdr.h
    frame_capture_list.cpp
    frame_capture_list.h
    slot_vector.h
    socket_types.h
    sparse_large_vector.cpp
    sparse_large_vector.h
    stb.cpp
    stb.h
    steady_clock.cpp
    steady_clock.h
    terminate_handler.cpp
    terminate_handler.h
    stream.cpp
    stream.h
    string_util.cpp
    string_util.h
    swap.h
    thread.cpp
    thread.h
    driver_shader_cache.cpp
    driver_shader_cache.h
    adpf.cpp
    adpf.h
    thread_queue_list.h
    thread_worker.h
    threadsafe_queue.h
    time_zone.cpp
    time_zone.h
    tiny_mt.h
    tree.h
    typed_address.h
    uint128.h
    unique_function.h
    random.cpp
    random.h
    savestate/archive.cpp
    savestate/archive.h
    uuid.cpp
    uuid.h
    vector_math.h
    zbic_compression.cpp
    zbic_compression.h
    zstd_compression.cpp
    zstd_compression.h
    fs/ryujinx_compat.h fs/ryujinx_compat.cpp
    fs/symlink.h fs/symlink.cpp
    cpu_features.cpp
    cpu_features.h
    httplib.h
    net/ca_store.h net/net.h net/net.cpp
    container/unordered_map.h container/unordered_set.h)

set_source_files_properties(zbic_compression.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${ZBIC_INCLUDE_DIR}"
    COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:AppleClang,Clang,GNU>:-Wno-unused-function;-Wno-missing-declarations;-Wno-shadow>;$<$<CXX_COMPILER_ID:MSVC>:/wd4505;/wd5245>")

if (NOT MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$")
    target_sources(common PRIVATE boost_throw_exception.cpp)
    target_compile_options(common PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>)
    target_compile_options(common_exception_boundary PRIVATE -fexceptions)
endif()
target_link_libraries(common PRIVATE common_exception_boundary)

if(WIN32)
    target_sources(common PRIVATE windows/cpu_layout.cpp windows/cpu_layout.h windows/timer_resolution.cpp
        windows/timer_resolution.h)
    target_link_libraries(common PRIVATE ntdll)
endif()

if(NOT WIN32)
    target_sources(common PRIVATE signal_chain.cpp signal_chain.h)
endif()

if(ANDROID)
    target_sources(
        common
        PUBLIC fs/fs_android.cpp
        fs/fs_android.h
        android/android_common.cpp
        android/android_common.h
        android/id_cache.cpp
        android/id_cache.h
        android/multiplayer/multiplayer.cpp
        android/multiplayer/multiplayer.h
        android/applets/software_keyboard.cpp
        android/applets/software_keyboard.h
        android/applets/web_browser.cpp
        android/applets/web_browser.h)
endif()

if(ARCHITECTURE_x86_64)
    target_sources(
        common
        PRIVATE
        x64/rdtsc.cpp
        x64/rdtsc.h
        x64/xbyak.h)
    target_link_libraries(common PRIVATE xbyak::xbyak)
endif()

if(MSVC)
    target_compile_options(
        common
        PRIVATE /we4242
        /we4254
        /we4800
    )
else()
    set_source_files_properties(
        stb.cpp
        PROPERTIES
        COMPILE_OPTIONS
        "-Wno-implicit-fallthrough;-Wno-missing-declarations;-Wno-missing-field-initializers")

    if(CXX_GCC AND CMAKE_BUILD_TYPE MATCHES "Debug")
        set_property(
            SOURCE stb.cpp
            APPEND
            PROPERTY COMPILE_OPTIONS ";-O2")
    endif()
endif()

if(CXX_CLANG)
    target_compile_options(common PRIVATE
        $<$<COMPILE_LANGUAGE:C,CXX>:-fsized-deallocation>
        $<$<COMPILE_LANGUAGE:C,CXX>:-Wunreachable-code-aggressive>)
    target_compile_definitions(
        common
        PRIVATE
        $<$<VERSION_LESS:$<CXX_COMPILER_VERSION>,15>:CANNOT_EXPLICITLY_INSTANTIATE>)
endif()

if (BOOST_NO_HEADERS)
    target_link_libraries(common PUBLIC Boost::algorithm Boost::heap Boost::icl Boost::pool)
else()
    target_link_libraries(common PUBLIC Boost::headers)
endif()
target_link_libraries(common PRIVATE OpenSSL::SSL)
target_link_libraries(common PUBLIC Boost::filesystem Boost::context httplib::httplib nlohmann_json::nlohmann_json)

if (lz4_ADDED)
    target_include_directories(common PRIVATE ${lz4_SOURCE_DIR}/lib)
endif()

target_link_libraries(common PUBLIC fmt::fmt stb::headers Threads::Threads)
target_link_libraries(common PRIVATE lz4::lz4 zstd::zstd)

if (WIN32)
    target_link_libraries(common PRIVATE LLVM::Demangle)
endif()

if(ANDROID)
    target_link_libraries(common PRIVATE android)
endif()

create_target_directory_groups(common)
