cmake_minimum_required(VERSION 3.24)
project(ivcoop VERSION 0.1.0 LANGUAGES C CXX)

include(FetchContent)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(IVCOOP_BUILD_CLIENT "Build plugins/ivcoop.asi (requires Win32 x86)" ON)
option(IVCOOP_BUILD_RELAY "Build standalone UDP relay/signaling server" ON)
option(IVCOOP_BUILD_TESTS "Build C++ unit tests" ON)

if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "GTA IV is 32-bit (x86). Configure with -A Win32 to build ivcoop.asi.")
endif()

# ENet UDP networking library (pinned tag v1.3.18; built directly as static C lib for CMake 4.x compatibility)
FetchContent_Declare(
    enet_src
    URL https://github.com/lsalzman/enet/archive/refs/tags/v1.3.18.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR __ivcoop_skip_upstream_cmake__
)
FetchContent_MakeAvailable(enet_src)

set(ENET_SOURCES
    ${enet_src_SOURCE_DIR}/callbacks.c
    ${enet_src_SOURCE_DIR}/compress.c
    ${enet_src_SOURCE_DIR}/host.c
    ${enet_src_SOURCE_DIR}/list.c
    ${enet_src_SOURCE_DIR}/packet.c
    ${enet_src_SOURCE_DIR}/peer.c
    ${enet_src_SOURCE_DIR}/protocol.c
)
# The platform socket file is copied with enet_socket_send renamed to enet_socket_send_raw;
# src/net/enet_send_hook.c provides enet_socket_send so the single-port relay can wrap
# datagrams addressed to relayed peers (see docs/RELAY.md).
if(WIN32)
    set(ENET_PLATFORM_SOURCE ${enet_src_SOURCE_DIR}/win32.c)
else()
    set(ENET_PLATFORM_SOURCE ${enet_src_SOURCE_DIR}/unix.c)
endif()
get_filename_component(ENET_PLATFORM_NAME "${ENET_PLATFORM_SOURCE}" NAME)
file(READ "${ENET_PLATFORM_SOURCE}" ENET_PLATFORM_CODE)
string(REPLACE "enet_socket_send (ENetSocket socket" "enet_socket_send_raw (ENetSocket socket"
       ENET_PLATFORM_PATCHED "${ENET_PLATFORM_CODE}")
if(ENET_PLATFORM_PATCHED STREQUAL ENET_PLATFORM_CODE)
    message(FATAL_ERROR "Could not hook enet_socket_send in ${ENET_PLATFORM_SOURCE}")
endif()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/enet_patched/${ENET_PLATFORM_NAME}" CONTENT "${ENET_PLATFORM_PATCHED}")
list(APPEND ENET_SOURCES
    "${CMAKE_CURRENT_BINARY_DIR}/enet_patched/${ENET_PLATFORM_NAME}"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/net/enet_send_hook.c")

add_library(ivcoop_enet STATIC ${ENET_SOURCES})
target_include_directories(ivcoop_enet PUBLIC ${enet_src_SOURCE_DIR}/include PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(WIN32)
    target_link_libraries(ivcoop_enet PUBLIC ws2_32 winmm)
    target_compile_definitions(ivcoop_enet PRIVATE _WINSOCK_DEPRECATED_NO_WARNINGS)
endif()

# Core platform-independent library (common layer)
add_library(ivcoop_common STATIC
    src/common/protocol/serializer.cpp
    src/common/protocol/messages.cpp
    src/common/protocol/invite_code.cpp
    src/common/i18n/i18n.cpp
    src/common/logging/crash_log.cpp
    src/common/logging/log.cpp
    src/common/logging/timeline.cpp
)
target_include_directories(ivcoop_common PUBLIC src)

if(MSVC)
    target_compile_options(ivcoop_common PUBLIC /W4 /permissive- /utf-8)
    target_compile_definitions(ivcoop_common PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
else()
    target_compile_options(ivcoop_common PUBLIC -Wall -Wextra -Wpedantic)
endif()

# Networking layer (ENet UDP transport + LAN discovery + snapshot interpolation)
add_library(ivcoop_net STATIC
    src/net/transport.cpp
    src/net/lan_discovery.cpp
    src/net/snapshot_buffer.cpp
    src/net/steam/steam_session.cpp
)
target_include_directories(ivcoop_net PUBLIC src)
target_link_libraries(ivcoop_net PUBLIC ivcoop_common ivcoop_enet)

# Feature slices library (shared by client and tests; strictly isolated per FSD)
add_library(ivcoop_features STATIC
    src/features/session/session_service.cpp
    src/features/player_sync/player_sync_service.cpp
    src/features/vehicle_sync/vehicle_sync_service.cpp
    src/features/world_sync/world_sync_service.cpp
    src/features/mission_sync/mission_sync_service.cpp
    src/features/cutscene_sync/cutscene_sync_service.cpp
    src/features/activities/activities_service.cpp
    src/features/skins/skins_service.cpp
    src/features/animations/animations_service.cpp
    src/features/comms/comms_service.cpp
)
target_include_directories(ivcoop_features PUBLIC src)
target_link_libraries(ivcoop_features PUBLIC ivcoop_common ivcoop_net)

if(IVCOOP_BUILD_RELAY)
    add_executable(ivcoop_relay src/server/relay_main.cpp)
    target_link_libraries(ivcoop_relay PRIVATE ivcoop_common ivcoop_net)
endif()

if((WIN32 AND IVCOOP_BUILD_CLIENT) OR IVCOOP_BUILD_TESTS)
    set(IVCOOP_EPISODE_MODELS "")
    foreach(episode IN ITEMS IV TLAD TBoGT)
        string(TOLOWER "${episode}" episode_code)
        set(manifest "${CMAKE_CURRENT_SOURCE_DIR}/data/episodes/${episode_code}.json")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${manifest}")
        file(READ "${manifest}" manifest_json)
        foreach(field IN ITEMS default_partner_models skins sync_vehicle_models weapons)
            string(JSON model_count LENGTH "${manifest_json}" "${field}")
            if(model_count LESS 1)
                message(FATAL_ERROR "${manifest}: ${field} must contain at least one model")
            endif()
            math(EXPR last_model "${model_count} - 1")
            foreach(index RANGE ${last_model})
                string(JSON model GET "${manifest_json}" "${field}" ${index})
                if(NOT model MATCHES "^[A-Z0-9_]+$")
                    message(FATAL_ERROR "${manifest}: invalid model name ${model}")
                endif()
                string(APPEND IVCOOP_EPISODE_MODELS "    ${field}[common::Episode::${episode}].push_back(\"${model}\");\n")
            endforeach()
        endforeach()
    endforeach()
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/episode_models.inc" CONTENT "${IVCOOP_EPISODE_MODELS}")
    add_library(ivcoop_game STATIC
        src/game/episode_guard.cpp
        src/game/pattern_scanner.cpp
        src/game/main_thread_queue.cpp
        src/game/signatures/ce_1_2_0_59.cpp
    )
    target_include_directories(ivcoop_game PUBLIC src PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(ivcoop_game PUBLIC ivcoop_common)
endif()

if(WIN32 AND IVCOOP_BUILD_CLIENT)
    set(IVCOOP_SESSION_LOCALES "")
    foreach(locale IN ITEMS en-US pt-BR)
        set(locale_path "${CMAKE_CURRENT_SOURCE_DIR}/data/locales/${locale}.json")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${locale_path}")
        file(READ "${locale_path}" locale_json)
        string(JSON locale_count LENGTH "${locale_json}")
        math(EXPR last_message "${locale_count} - 1")
        foreach(index RANGE ${last_message})
            string(JSON key MEMBER "${locale_json}" ${index})
            if(key MATCHES "^(app|menu|status|error)\\.")
                string(JSON message GET "${locale_json}" "${key}")
                string(APPEND IVCOOP_SESSION_LOCALES "    if (language == \"${locale}\") store.Set(\"${key}\", R\"locale(${message})locale\");\n")
            endif()
        endforeach()
    endforeach()
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/session_locales.inc" CONTENT "${IVCOOP_SESSION_LOCALES}")
    set(minhook_url "https://codeload.github.com/TsudaKageyu/minhook/tar.gz/refs/tags/v1.3.4")
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.cache/minhook-v1.3.4.tar.gz")
        set(minhook_url "${CMAKE_CURRENT_SOURCE_DIR}/.cache/minhook-v1.3.4.tar.gz")
    endif()
    FetchContent_Declare(minhook URL "${minhook_url}"
        URL_HASH SHA256=1aebeae4ca898330c507860acc2fca2eb335fe446a3a2b8444c3bf8b2660a14e
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE SOURCE_SUBDIR __ivcoop_skip_upstream_cmake__)
    FetchContent_MakeAvailable(minhook)
    add_library(ivcoop_minhook STATIC
        "${minhook_SOURCE_DIR}/src/buffer.c"
        "${minhook_SOURCE_DIR}/src/hook.c"
        "${minhook_SOURCE_DIR}/src/trampoline.c"
        "${minhook_SOURCE_DIR}/src/hde/hde32.c"
    )
    target_include_directories(ivcoop_minhook PUBLIC "${minhook_SOURCE_DIR}/include")
    target_sources(ivcoop_game PRIVATE src/game/rage_runtime.cpp src/game/rage_game_bridge.cpp src/game/player_peds.cpp)
    target_link_libraries(ivcoop_game PRIVATE ivcoop_minhook version)

    add_library(ivcoop_client SHARED
        src/client/dllmain.cpp
        src/client/coop_runtime.cpp
        src/ui/overlay_manager.cpp
        src/ui/session_menu.cpp
    )
    target_include_directories(ivcoop_client PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    # Version shown in game (F9 header, load banner, ivcoop.log). Published builds MUST set both to the
    # values given to tools/publish_update.py (it refuses an .asi without the matching build marker).
    set(IVCOOP_RELEASE_VERSION "${PROJECT_VERSION}-dev" CACHE STRING "IV-COOP release version shown in game")
    set(IVCOOP_RELEASE_REVISION "0" CACHE STRING "Update-feed revision of this build (0 = local build)")
    target_compile_definitions(ivcoop_client PRIVATE
        IVCOOP_VERSION_STRING="${IVCOOP_RELEASE_VERSION}"
        IVCOOP_REVISION_STRING="${IVCOOP_RELEASE_REVISION}")
    # Relay endpoint ("host:port") baked into published builds; empty = host directly.
    # Players can override it with the IVCOOP_RELAY environment variable ("off" disables).
    set(IVCOOP_DEFAULT_RELAY "" CACHE STRING "Default IV-COOP UDP relay (host:port) for ivcoop.asi")
    target_compile_definitions(ivcoop_client PRIVATE IVCOOP_DEFAULT_RELAY="${IVCOOP_DEFAULT_RELAY}")
    target_link_libraries(ivcoop_client PRIVATE ivcoop_common ivcoop_net ivcoop_game ivcoop_features iphlpapi)
    set_target_properties(ivcoop_client PROPERTIES
        OUTPUT_NAME "ivcoop"
        SUFFIX ".asi"
    )
endif()

if(IVCOOP_BUILD_TESTS)
    enable_testing()
    add_executable(ivcoop_tests
        tests/cpp/main_tests.cpp
        src/client/coop_runtime.cpp
        src/ui/overlay_manager.cpp
    )
    target_link_libraries(ivcoop_tests PRIVATE ivcoop_common ivcoop_net ivcoop_features ivcoop_game)
    add_test(NAME ivcoop_unit_tests COMMAND ivcoop_tests)
endif()
