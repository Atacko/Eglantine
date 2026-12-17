# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

# SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)

if (YUZU_USE_BUNDLED_QT AND LINUX)
    set(CMAKE_BUILD_RPATH "${CMAKE_BINARY_DIR}/bin/lib/")
endif()

find_package(Qt6 REQUIRED COMPONENTS Widgets)

add_executable(yuzu
    Info.plist
    about_dialog.cpp
    about_dialog.h
    aboutdialog.ui
    applets/qt_amiibo_settings.cpp
    applets/qt_amiibo_settings.h
    applets/qt_amiibo_settings.ui
    applets/qt_controller.cpp
    applets/qt_controller.h
    applets/qt_controller.ui
    applets/qt_error.cpp
    applets/qt_error.h
    applets/qt_profile_select.cpp
    applets/qt_profile_select.h
    applets/qt_software_keyboard.cpp
    applets/qt_software_keyboard.h
    applets/qt_software_keyboard.ui
    applets/qt_web_browser.cpp
    applets/qt_web_browser.h
    applets/qt_web_browser_scripts.h
    bootmanager.cpp
    bootmanager.h
    configuration/configuration_shared.cpp
    configuration/configuration_shared.h
    configuration/configure.ui
    configuration/configure_applets.cpp
    configuration/configure_applets.h
    configuration/configure_applets.ui
    configuration/configure_audio.cpp
    configuration/configure_audio.h
    configuration/configure_audio.ui
    configuration/configure_camera.cpp
    configuration/configure_camera.h
    configuration/configure_camera.ui
    configuration/configure_cpu.cpp
    configuration/configure_cpu.h
    configuration/configure_cpu.ui
    configuration/configure_cpu_debug.cpp
    configuration/configure_cpu_debug.h
    configuration/configure_cpu_debug.ui
    configuration/configure_debug.cpp
    configuration/configure_debug.h
    configuration/configure_debug.ui
    configuration/configure_debug_controller.cpp
    configuration/configure_debug_controller.h
    configuration/configure_debug_controller.ui
    configuration/configure_debug_tab.cpp
    configuration/configure_debug_tab.h
    configuration/configure_debug_tab.ui
    configuration/configure_dialog.cpp
    configuration/configure_dialog.h
    configuration/configure_filesystem.cpp
    configuration/configure_filesystem.h
    configuration/configure_filesystem.ui
    configuration/configure_general.cpp
    configuration/configure_general.h
    configuration/configure_general.ui
    configuration/configure_graphics.cpp
    configuration/configure_graphics.h
    configuration/nvidia_dlss_panel.cpp
    configuration/nvidia_dlss_panel.h
    configuration/configure_graphics.ui
    configuration/configure_frame_generation.cpp
    configuration/configure_frame_generation.h
    configuration/configure_graphics_advanced.cpp
    configuration/configure_graphics_advanced.h
    configuration/configure_graphics_advanced.ui
    configuration/configure_graphics_extensions.cpp
    configuration/configure_graphics_extensions.h
    configuration/configure_graphics_extensions.ui
    configuration/configure_performance.cpp
    configuration/configure_performance.h
    configuration/configure_hotkeys.cpp
    configuration/configure_hotkeys.h
    configuration/configure_hotkeys.ui
    configuration/configure_input.cpp
    configuration/configure_input.h
    configuration/configure_input.ui
    configuration/configure_input_advanced.cpp
    configuration/configure_input_advanced.h
    configuration/configure_input_advanced.ui
    configuration/configure_input_per_game.cpp
    configuration/configure_input_per_game.h
    configuration/configure_input_per_game.ui
    configuration/configure_input_player.cpp
    configuration/configure_input_player.h
    configuration/configure_input_player.ui
    configuration/configure_input_player_widget.cpp
    configuration/configure_input_player_widget.h
    configuration/configure_input_profile_dialog.cpp
    configuration/configure_input_profile_dialog.h
    configuration/configure_input_profile_dialog.ui
    configuration/configure_mouse_panning.cpp
    configuration/configure_mouse_panning.h
    configuration/configure_mouse_panning.ui
    configuration/configure_motion_touch.cpp
    configuration/configure_motion_touch.h
    configuration/configure_motion_touch.ui
    configuration/configure_per_game.cpp
    configuration/configure_per_game.h
    configuration/configure_per_game.ui
    configuration/configure_per_game_tweaks.cpp
    configuration/configure_per_game_tweaks.h
    configuration/configure_per_game_addons.cpp
    configuration/configure_per_game_addons.h
    configuration/configure_per_game_addons.ui
    configuration/configure_profile_manager.cpp
    configuration/configure_profile_manager.h
    configuration/configure_profile_manager.ui
    configuration/configure_ringcon.cpp
    configuration/configure_ringcon.h
    configuration/configure_ringcon.ui
    configuration/configure_network.cpp
    configuration/configure_network.h
    configuration/configure_network.ui
    configuration/configure_system.cpp
    configuration/configure_system.h
    configuration/configure_system.ui
    configuration/configure_tas.cpp
    configuration/configure_tas.h
    configuration/configure_tas.ui
    configuration/configure_touch_from_button.cpp
    configuration/configure_touch_from_button.h
    configuration/configure_touch_from_button.ui
    configuration/configure_touchscreen_advanced.cpp
    configuration/configure_touchscreen_advanced.h
    configuration/configure_touchscreen_advanced.ui
    configuration/configure_touch_widget.h
    configuration/configure_ui.cpp
    configuration/configure_ui.h
    configuration/configure_ui.ui
    configuration/configure_hd_rumble.cpp
    configuration/configure_hd_rumble.h
    configuration/configure_vibration.cpp
    configuration/configure_vibration.h
    configuration/configure_vibration.ui
    configuration/configure_web.cpp
    configuration/configure_web.h
    configuration/configure_web.ui
    configuration/input_profiles.cpp
    configuration/input_profiles.h
    configuration/shared_widget.cpp
    configuration/shared_widget.h
    configuration/vtx_hle_grey.cpp
    configuration/vtx_hle_grey.h
    debugger/console.cpp
    debugger/console.h
    debugger/controller.cpp
    debugger/controller.h

    game/game_list.cpp game/game_list.h
    game/flat_game_list.cpp game/flat_game_list.h
    game/game_grid.cpp game/game_grid.h

    game/game_tree.h game/game_tree.cpp
    game/game_card.h game/game_card.cpp
    game/search_field.h game/search_field.cpp

    hotkeys.cpp
    hotkeys.h
    install_dialog.cpp
    install_dialog.h
    loading_screen.cpp
    loading_screen.h

    main.cpp

    multiplayer/chat_room.cpp
    multiplayer/chat_room.h
    multiplayer/chat_room.ui
    multiplayer/client_room.h
    multiplayer/client_room.cpp
    multiplayer/client_room.ui
    multiplayer/direct_connect.cpp
    multiplayer/direct_connect.h
    multiplayer/direct_connect.ui
    multiplayer/host_room.cpp
    multiplayer/host_room.h
    multiplayer/host_room.ui
    multiplayer/lobby.cpp
    multiplayer/lobby.h
    multiplayer/lobby.ui
    multiplayer/lobby_p.h
    multiplayer/message.cpp
    multiplayer/message.h
    multiplayer/moderation_dialog.cpp
    multiplayer/moderation_dialog.h
    multiplayer/moderation_dialog.ui
    multiplayer/state.cpp
    multiplayer/state.h
    multiplayer/validation.h
    nx2_switches.h
    startup_checks.cpp
    startup_checks.h
    set_play_time_dialog.cpp
    set_play_time_dialog.h
    util/clickable_label.cpp
    util/clickable_label.h
    util/controller_navigation.cpp
    util/controller_navigation.h
    util/limitable_input_dialog.cpp
    util/limitable_input_dialog.h
    util/overlay_dialog.cpp
    util/overlay_dialog.h
    util/overlay_dialog.ui
    util/sequence_dialog/sequence_dialog.cpp
    util/sequence_dialog/sequence_dialog.h
    util/url_request_interceptor.cpp
    util/url_request_interceptor.h
    util/util.cpp
    util/util.h
    util/icon_search.cpp
    util/icon_search.h

    user_data_migration.h user_data_migration.cpp

    yuzu.qrc
    yuzu.rc
    migration_dialog.h migration_dialog.cpp
    nup_dialogs.h nup_dialogs.cpp
    music_extract_dialog.h music_extract_dialog.cpp
    shader_warm_dialog.h shader_warm_dialog.cpp
    migration_worker.h migration_worker.cpp
    libqt_common.h libqt_common.cpp

    deps_dialog.cpp deps_dialog.h deps_dialog.ui

    data_dialog.h data_dialog.cpp data_dialog.ui
    data_widget.ui
    ryujinx_dialog.h ryujinx_dialog.cpp ryujinx_dialog.ui
    main_window.h main_window.cpp main.ui
    recommended_settings_dialog.h recommended_settings_dialog.cpp

    configuration/system/new_user_dialog.h configuration/system/new_user_dialog.cpp configuration/system/new_user_dialog.ui
    configuration/system/profile_avatar_dialog.h configuration/system/profile_avatar_dialog.cpp
    configuration/addon/mod_select_dialog.h configuration/addon/mod_select_dialog.cpp configuration/addon/mod_select_dialog.ui

    render/game_overlay_surface.h
    render/performance_overlay.h render/performance_overlay.cpp
    render/shader_status_overlay.h render/shader_status_overlay.cpp
    render/perf_overlay_layout.h
    render/perf_sampler.h render/perf_sampler.cpp
    updater/download.h updater/download.cpp
    updater/update_dialog.h updater/update_dialog.cpp updater/update_dialog.ui
    game/common.h
    game/carousel.h game/carousel.cpp
    game/home_background.h game/home_background.cpp
    game/home_customize_panel.h game/home_customize_panel.cpp
    game/home_side_panel.h game/home_side_panel.cpp
    game/menu_icons.h game/menu_icons.cpp
    game/game_details_panel.h game/game_details_panel.cpp
    game/game_details_info.h
    game/add_on_list.h game/add_on_list.cpp
    game/game_artwork.h game/game_artwork.cpp
)

set_target_properties(yuzu PROPERTIES OUTPUT_NAME "eglantine")

add_custom_command(TARGET yuzu POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${PROJECT_SOURCE_DIR}/dist/nx2_switches.txt" "$<TARGET_FILE_DIR:yuzu>/nx2_switches.txt"
    VERBATIM)

if (WIN32 AND ENABLE_RENHDRUM AND RENHDRUM_DLL)
    if (NOT EXISTS "${RENHDRUM_DLL}")
        message(FATAL_ERROR "RENHDRUM_DLL does not exist: ${RENHDRUM_DLL}")
    endif()
    add_custom_command(TARGET yuzu POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${RENHDRUM_DLL}" "$<TARGET_FILE_DIR:yuzu>/renhdrum.dll"
        COMMENT "Bundling renhdrum.dll next to the emulator"
        VERBATIM)
endif()

if (YUZU_CRASH_DUMPS)
    target_sources(yuzu PRIVATE
        breakpad.cpp
        breakpad.h)

    target_link_libraries(yuzu PRIVATE libbreakpad_client)
    target_compile_definitions(yuzu PRIVATE YUZU_CRASH_DUMPS)
endif()

if (ENABLE_RESHADE)
    target_sources(yuzu PRIVATE
        configuration/configure_post_processing.cpp
        configuration/configure_post_processing.h)
endif()

if (CXX_CLANG)
    target_compile_definitions(yuzu PRIVATE
        $<$<VERSION_LESS:$<CXX_COMPILER_VERSION>,15>:CANNOT_EXPLICITLY_INSTANTIATE>)
endif()

file(GLOB_RECURSE ICONS ${PROJECT_SOURCE_DIR}/dist/icons/*)
set(THEMES
    ${PROJECT_SOURCE_DIR}/dist/qt_themes/default/default.qrc
    ${PROJECT_SOURCE_DIR}/dist/icons/ui/ui.qrc
)

if (ENABLE_UPDATE_CHECKER)
    target_compile_definitions(yuzu PUBLIC ENABLE_UPDATE_CHECKER)
    target_sources(yuzu PRIVATE
        updater/tester_build_dialog.cpp updater/tester_build_dialog.h
        updater/tester_build_launcher.cpp updater/tester_build_launcher.h
        updater/tester_build_monitor.cpp updater/tester_build_monitor.h
        configuration/update_settings_panel.cpp configuration/update_settings_panel.h
        configuration/experimental_builds_panel.cpp configuration/experimental_builds_panel.h
        updater/tester_build_main.cpp updater/tester_build_main.h
        updater/tester_build_runner.cpp updater/tester_build_runner.h
        updater/version_manager_dialog.cpp updater/version_manager_dialog.h)
    target_link_libraries(yuzu PRIVATE QuaZip::QuaZip)
endif()

if (ENABLE_QT_TRANSLATION)
    set(YUZU_QT_LANGUAGES "${PROJECT_SOURCE_DIR}/dist/languages" CACHE PATH "Path to the translation bundle for the Qt frontend")
    option(GENERATE_QT_TRANSLATION "Generate en.ts as the translation source file" OFF)
    option(WORKAROUND_BROKEN_LUPDATE "Run lupdate directly through CMake if Qt's convenience wrappers don't work" OFF)

    if (GENERATE_QT_TRANSLATION)
        get_target_property(SRCS yuzu SOURCES)
        set_source_files_properties(${YUZU_QT_LANGUAGES}/en.ts PROPERTIES OUTPUT_LOCATION "${CMAKE_CURRENT_BINARY_DIR}/translations")
        if (WORKAROUND_BROKEN_LUPDATE)
            add_custom_command(OUTPUT ${YUZU_QT_LANGUAGES}/en.ts
                COMMAND lupdate
                    -source-language en_US
                    -target-language en_US
                    ${SRCS}
                    ${UIS}
                    -ts ${YUZU_QT_LANGUAGES}/en.ts
                DEPENDS
                    ${SRCS}
                    ${UIS}
                WORKING_DIRECTORY
                    ${CMAKE_CURRENT_SOURCE_DIR})
        else()
            qt_create_translation(QM_FILES
                ${SRCS}
                ${UIS}
                ${YUZU_QT_LANGUAGES}/en.ts
            OPTIONS
                -source-language en_US
                -target-language en_US)
        endif()

        set(GENERATED_PLURALS_FILE ${PROJECT_SOURCE_DIR}/dist/english_plurals/generated_en.ts)
        set_source_files_properties(${GENERATED_PLURALS_FILE} PROPERTIES OUTPUT_LOCATION "${CMAKE_CURRENT_BINARY_DIR}/plurals")
        if (WORKAROUND_BROKEN_LUPDATE)
            add_custom_command(OUTPUT ${GENERATED_PLURALS_FILE}
                COMMAND lupdate
                    -source-language en_US
                    -target-language en_US
                    ${SRCS}
                    ${UIS}
                    -ts ${GENERATED_PLURALS_FILE}
                DEPENDS
                    ${SRCS}
                    ${UIS}
                WORKING_DIRECTORY
                    ${CMAKE_CURRENT_SOURCE_DIR})
        else()
            qt_create_translation(QM_FILES ${SRCS} ${UIS} ${GENERATED_PLURALS_FILE} OPTIONS -pluralonly -source-language en_US -target-language en_US)
        endif()

        add_custom_target(translation ALL DEPENDS ${YUZU_QT_LANGUAGES}/en.ts ${GENERATED_PLURALS_FILE})
    endif()

    file(GLOB_RECURSE LANGUAGES_TS ${YUZU_QT_LANGUAGES}/*.ts)
    list(REMOVE_ITEM LANGUAGES_TS ${YUZU_QT_LANGUAGES}/en.ts)

    qt_add_translation(LANGUAGES_QM ${LANGUAGES_TS})

    qt_add_translation(LANGUAGES_QM ${PROJECT_SOURCE_DIR}/dist/english_plurals/en.ts)

    set(LANGUAGES_QRC ${CMAKE_CURRENT_BINARY_DIR}/languages.qrc)
    file(WRITE ${LANGUAGES_QRC} "<RCC><qresource prefix=\"languages\">\n")
    foreach (QM ${LANGUAGES_QM})
        get_filename_component(QM_FILE ${QM} NAME)
        file(APPEND ${LANGUAGES_QRC} "<file>${QM_FILE}</file>\n")
    endforeach (QM)
    file(APPEND ${LANGUAGES_QRC} "</qresource></RCC>")

    qt_add_resources(LANGUAGES ${LANGUAGES_QRC})
else()
    set(LANGUAGES)
endif()

target_sources(yuzu
    PRIVATE
        ${ICONS}
        ${LANGUAGES}
        ${THEMES})

if (APPLE)
    target_sources(yuzu PRIVATE util/macos_sleep.cpp util/macos_sleep.h)

    set(_dist "${CMAKE_SOURCE_DIR}/dist")
    if (CMAKE_GENERATOR MATCHES "Xcode")
        set(_icons "${_dist}/eglantine.icon")

        set_target_properties(yuzu PROPERTIES
            XCODE_ATTRIBUTE_ASSETCATALOG_COMPILER_APPICON_NAME eglantine
            MACOSX_BUNDLE_ICON_FILE eglantine
            XCODE_ATTRIBUTE_CODE_SIGNING_REQUIRED ON
            XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED ON)
    else()
        set(_icons "${_dist}/eglantine.icns" "${_dist}/Assets.car")
    endif()

    set_source_files_properties(${_icons} PROPERTIES
        MACOSX_PACKAGE_LOCATION Resources)
    target_sources(yuzu PRIVATE ${_icons})

    set_target_properties(yuzu PROPERTIES MACOSX_BUNDLE TRUE)
    set_target_properties(yuzu PROPERTIES MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/Info.plist)

    set(CMAKE_FIND_LIBRARY_SUFFIXES ".dylib")
    find_library(MOLTENVK_LIBRARY MoltenVK REQUIRED)
    message(STATUS "Using MoltenVK at ${MOLTENVK_LIBRARY}.")

    set_source_files_properties(${MOLTENVK_LIBRARY} PROPERTIES
        MACOSX_PACKAGE_LOCATION Frameworks
        XCODE_FILE_ATTRIBUTES "CodeSignOnCopy")
    target_sources(yuzu PRIVATE ${MOLTENVK_LIBRARY})
elseif(WIN32)
    target_link_libraries(yuzu PRIVATE Qt6::EntryPointPrivate)
    target_link_libraries(yuzu PRIVATE wintrust crypt32)
    if(MSVC)
        target_link_libraries(yuzu PRIVATE version.lib)
        set_target_properties(yuzu PROPERTIES LINK_FLAGS_RELEASE "/SUBSYSTEM:WINDOWS")
    elseif(MINGW)
        set_target_properties(yuzu PROPERTIES LINK_FLAGS_RELEASE "-Wl,--subsystem,windows")
        target_link_libraries(yuzu PRIVATE dwmapi)
    endif()
endif()

target_link_libraries(yuzu PRIVATE nlohmann_json::nlohmann_json)

if (ENABLE_MCP_SERVER)
    target_sources(yuzu PRIVATE mcp_host_qt.cpp mcp_host_qt.h
        configuration/configure_mcp.cpp configuration/configure_mcp.h)
    target_link_libraries(yuzu PRIVATE mcp)
    target_compile_definitions(yuzu PRIVATE YUZU_ENABLE_MCP)
endif()
target_link_libraries(yuzu PRIVATE common core input_common frontend_common network video_core qt_common)
target_link_libraries(yuzu PRIVATE Boost::headers Qt6::Widgets Qt6::Charts Qt6::Concurrent)
target_link_libraries(yuzu PRIVATE ZLIB::ZLIB)
target_link_libraries(yuzu PRIVATE ${PLATFORM_LIBRARIES} Threads::Threads)
if (ENABLE_OPENGL)
    target_link_libraries(yuzu PRIVATE glad)
endif()

if (UNIX AND NOT APPLE)
    target_link_libraries(yuzu PRIVATE Qt6::DBus)
endif()

if (ENABLE_WEB_SERVICE)
    target_compile_definitions(yuzu PRIVATE ENABLE_WEB_SERVICE)
endif()

if (YUZU_USE_QT_MULTIMEDIA)
    target_link_libraries(yuzu PRIVATE Qt6::Multimedia)
    target_compile_definitions(yuzu PRIVATE YUZU_USE_QT_MULTIMEDIA)
endif ()

if (YUZU_USE_QT_WEB_ENGINE)
    target_link_libraries(yuzu PRIVATE Qt6::WebEngineCore Qt6::WebEngineWidgets)
    target_compile_definitions(yuzu PRIVATE YUZU_USE_QT_WEB_ENGINE)
endif ()

if(UNIX AND NOT APPLE)
    install(TARGETS yuzu)
endif()

if (WIN32 AND NOT YUZU_USE_BUNDLED_QT)
    if (TARGET Qt6::windeployqt)
        set(WINDEPLOYQT_EXECUTABLE "$<TARGET_FILE:Qt6::windeployqt>")
    else()
        find_program(WINDEPLOYQT_EXECUTABLE NAMES windeployqt6 windeployqt
                     HINTS "${QT_HOST_PATH}/bin" "${QT_TARGET_PATH}/bin")
    endif()
    if (WINDEPLOYQT_EXECUTABLE)
        set(YUZU_EXE_DIR "$<TARGET_FILE_DIR:yuzu>")
        set(YUZU_WINDEPLOYQT_EXTRA_ARGS "")
        if (MINGW)
            set(YUZU_WINDEPLOYQT_EXTRA_ARGS --exclude-plugins qglib)
        endif()
        add_custom_command(TARGET yuzu POST_BUILD COMMAND ${WINDEPLOYQT_EXECUTABLE} "$<TARGET_FILE:yuzu>" --dir "${YUZU_EXE_DIR}" --libdir "${YUZU_EXE_DIR}" --plugindir "${YUZU_EXE_DIR}/plugins" --no-compiler-runtime --no-opengl-sw --no-system-d3d-compiler --no-translations --verbose 1 ${YUZU_WINDEPLOYQT_EXTRA_ARGS})
    else()
        message(WARNING "windeployqt not found: copy the Qt DLLs next to the executable yourself")
    endif()
endif()

if (ARCHITECTURE_x86_64 OR ARCHITECTURE_arm64)
    target_link_libraries(yuzu PRIVATE dynarmic::dynarmic)
endif()

if (YUZU_ROOM)
    target_link_libraries(yuzu PRIVATE yuzu-room)
endif()

if (NOT MSVC AND (APPLE OR NOT YUZU_STATIC_BUILD))
    target_compile_options(yuzu PRIVATE
        $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-conversion>
        $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-unused-variable>
        $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-unused-parameter>
        $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-missing-field-initializers>)
endif()

if (CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$" AND NOT MSVC)
    set_property(SOURCE startup_checks.cpp APPEND PROPERTY COMPILE_OPTIONS -fno-exceptions)
endif()

target_link_libraries(yuzu PRIVATE OpenSSL::SSL OpenSSL::Crypto SDL3::SDL3)

if (TARGET eglantine_nxformat)
    target_sources(yuzu PRIVATE nx_tools.h nx_tools.cpp)
    target_link_libraries(yuzu PRIVATE eglantine_nxformat)
    target_compile_definitions(yuzu PRIVATE EGLANTINE_NX_TOOLS)
    if (MINGW)
        target_sources(yuzu PRIVATE nx_tools_loader.cpp)
        add_custom_command(TARGET yuzu POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${EGLANTINE_NXFORMAT_DLL}"
                    "$<TARGET_FILE_DIR:yuzu>")
    endif()
endif()
create_target_directory_groups(yuzu)

if (YUZU_QT_UI_TESTS)
    add_executable(qt-ui-tests
        tests/settings_restart_ui.cpp
        tests/settings_restart_ui.h
        configuration/configuration_shared.cpp
        configuration/configuration_shared.h
    )
    target_link_libraries(qt-ui-tests PRIVATE
        common frontend_common qt_common input_common
        Qt6::Widgets Qt6::Test)
    if (UNIX AND NOT APPLE)
        target_link_libraries(qt-ui-tests PRIVATE Qt6::DBus)
    endif()
    add_test(NAME qt-ui-tests COMMAND qt-ui-tests)
    set_tests_properties(qt-ui-tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    create_target_directory_groups(qt-ui-tests)
    if (NOT MSVC AND (APPLE OR NOT YUZU_STATIC_BUILD))
        target_compile_options(qt-ui-tests PRIVATE
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-conversion>
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-unused-variable>
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-unused-parameter>
            $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-missing-field-initializers>)
    endif()
endif()
