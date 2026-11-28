cmake_minimum_required(VERSION 3.25)
project(EchoesLauncher LANGUAGES C CXX)
option(ECHOES_PORTABLE_BUNDLE "Use only the runtime bundled beside the launcher" OFF)

set(ECHOES_WORK_ROOT "" CACHE PATH "Echoes work root containing echoes-build.json")
if(NOT EXISTS "${ECHOES_WORK_ROOT}/echoes-build.json")
    message(FATAL_ERROR "Set ECHOES_WORK_ROOT to a built Echoes work directory")
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(SDL3 CONFIG REQUIRED)
file(READ "${ECHOES_WORK_ROOT}/echoes-build.json" runner)
string(JSON ECHOES_CONTROLLER_PROFILES ERROR_VARIABLE input_error GET "${runner}" controller_profiles)
if(input_error OR NOT ECHOES_CONTROLLER_PROFILES)
    set(ECHOES_CONTROLLER_PROFILES 0)
else()
    set(ECHOES_CONTROLLER_PROFILES 1)
endif()

string(JSON ECHOES_EFB_SUPERSAMPLING ERROR_VARIABLE scale_error GET "${runner}" efb_supersampling)
if(scale_error OR NOT ECHOES_EFB_SUPERSAMPLING)
    set(ECHOES_EFB_SUPERSAMPLING 0)
else()
    set(ECHOES_EFB_SUPERSAMPLING 1)
endif()

set(ECHOES_SCANOUT_INTERPOLATION 0)
set(ECHOES_KEYBOARD_MOUSE 0)
set(ECHOES_NETPLAY 0)
set(ECHOES_LOCAL_ROLLBACK 0)
set(ECHOES_PACKET_PIPE 0)
string(JSON ECHOES_NATIVE_HOST ERROR_VARIABLE host_error GET "${runner}" native_host)
if(NOT host_error AND NOT IS_ABSOLUTE "${ECHOES_NATIVE_HOST}")
    cmake_path(ABSOLUTE_PATH ECHOES_NATIVE_HOST BASE_DIRECTORY "${ECHOES_WORK_ROOT}")
endif()
if(NOT host_error AND EXISTS "${ECHOES_NATIVE_HOST}")
    file(READ "${ECHOES_NATIVE_HOST}" native_host)
    string(JSON interpolation ERROR_VARIABLE interpolation_error
        GET "${native_host}" configuration scanout_interpolation)
    if(WIN32 AND NOT interpolation_error AND interpolation)
        set(ECHOES_SCANOUT_INTERPOLATION 1)
    endif()
    string(JSON keyboard_mouse ERROR_VARIABLE keyboard_mouse_error
        GET "${native_host}" configuration keyboard_mouse)
    if(ECHOES_CONTROLLER_PROFILES AND NOT keyboard_mouse_error AND keyboard_mouse)
        set(ECHOES_KEYBOARD_MOUSE 1)
    endif()
    string(JSON netplay ERROR_VARIABLE netplay_error GET "${native_host}" configuration netplay)
    if(NOT netplay_error AND netplay)
        set(ECHOES_NETPLAY 1)
        string(JSON local_rollback ERROR_VARIABLE local_error GET "${native_host}" configuration local_rollback)
        if(NOT local_error AND local_rollback)
            set(ECHOES_LOCAL_ROLLBACK 1)
        endif()
        string(JSON packet_pipe ERROR_VARIABLE pipe_error GET "${native_host}" configuration netplay_packet_pipe)
        if(WIN32 AND NOT pipe_error AND packet_pipe)
            set(ECHOES_PACKET_PIPE 1)
        endif()
        string(JSON native_sha GET "${native_host}" sha256)
        string(SUBSTRING "${native_sha}" 0 24 ECHOES_NETPLAY_VERSION)
        # Abbreviated lobby discriminator. Complete build/content identity
        # still belongs in the runtime's pre-frame-0 agreement.
        set(ECHOES_NETPLAY_VERSION "lr4-${ECHOES_NETPLAY_VERSION}")
    endif()
endif()

set(ui "${CMAKE_CURRENT_SOURCE_DIR}/third_party/recomp-ui")
set(RECOMP_UI_ROOT "${ui}" CACHE PATH "Pinned recomp-ui source" FORCE)
set(RECOMP_UI_SDL3 ON CACHE BOOL "SDL3 launcher" FORCE)
set(RECOMP_UI_ENABLE_MODS ON CACHE BOOL "Echoes Mods page" FORCE)
include("${ui}/recomp_ui.cmake")
include(launcher/gamecube_ui.cmake)

set(ECHOES_PYTHON "${Python3_EXECUTABLE}")
if(WIN32)
    get_filename_component(python_bin "${Python3_EXECUTABLE}" DIRECTORY)
    if(EXISTS "${python_bin}/pythonw.exe")
        set(ECHOES_PYTHON "${python_bin}/pythonw.exe")
    endif()
endif()
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/title.json" title)
foreach(key IN ITEMS name disc_id disc_number revision disc_size disc_sha256)
    string(JSON ECHOES_${key} GET "${title}" ${key})
endforeach()
file(READ "${ECHOES_WORK_ROOT}/reference/ipl.json" firmware)
string(JSON ECHOES_IPL_SHA256 GET "${firmware}" identity firmware "ipl.bin")
string(JSON ECHOES_DSP_ROM_SHA256 GET "${firmware}" identity firmware "dsp_rom.bin")
string(JSON ECHOES_DSP_COEF_SHA256 GET "${firmware}" identity firmware "dsp_coef.bin")
configure_file(launcher/build_config.h.in build_config.h @ONLY)

add_executable(echoes_launcher launcher/main.cpp launcher/gamecube_memory_cards.cpp)
set_target_properties(echoes_launcher PROPERTIES OUTPUT_NAME "Metroid Prime 2 Echoes")
target_include_directories(echoes_launcher PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(echoes_launcher PRIVATE
    gcnllr/include
    gcnllr/third_party/lle/runtime/native/gx
    gcnllr/third_party/lle/runtime/include)
target_link_libraries(echoes_launcher PRIVATE SDL3::SDL3)
if(WIN32 AND CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
    # CMake embeds the manifest itself for the clang++ driver on Windows.
    target_sources(echoes_launcher PRIVATE "${ui}/windows/recomp_utf8.manifest")
    if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "GNU")
        # The shared manifest already declares asInvoker. Keep lld from
        # merging a second UAC element into that declaration.
        target_link_options(echoes_launcher PRIVATE "LINKER:/MANIFESTUAC:NO")
    endif()
endif()
recomp_target_launcher_ui(echoes_launcher CONSOLE gamecube
    BOXART "${CMAKE_CURRENT_SOURCE_DIR}/launcher/boxart.tga")
if(ECHOES_NETPLAY)
    if(ECHOES_PACKET_PIPE)
        set(RNET_ENABLE_ICE ON CACHE BOOL "Launcher retains the established ICE agents" FORCE)
    endif()
    include(gcnllr/cmake/RecompNet.cmake)
    gcnllr_add_recomp_net()
    recomp_target_launcher_netplay(echoes_launcher)
    if(ECHOES_PACKET_PIPE)
        add_executable(echoes_packet_bridge_test EXCLUDE_FROM_ALL tests/netplay_packet_bridge_test.cpp)
        target_compile_features(echoes_packet_bridge_test PRIVATE cxx_std_17)
        target_compile_definitions(echoes_packet_bridge_test PRIVATE SDL_MAIN_HANDLED)
        target_include_directories(echoes_packet_bridge_test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/launcher" "${RUI_SRC}" "${RUI_SRC}/common")
        target_link_libraries(echoes_packet_bridge_test PRIVATE SDL3::SDL3 recomp_net::recomp_net)
    endif()
    get_target_property(recomp_net_source recomp_net SOURCE_DIR)
    add_custom_command(TARGET echoes_launcher POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:echoes_launcher>/licenses/recomp-net"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${recomp_net_source}/LICENSE"
                "$<TARGET_FILE_DIR:echoes_launcher>/licenses/recomp-net/LICENSE"
        VERBATIM)
endif()
if(WIN32)
    set_target_properties(echoes_launcher PROPERTIES WIN32_EXECUTABLE TRUE)
    if(MSVC)
        target_compile_options(echoes_launcher PRIVATE /utf-8)
    endif()
    if(TARGET SDL3::SDL3-shared)
        add_custom_command(TARGET echoes_launcher POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:SDL3::SDL3-shared> $<TARGET_FILE_DIR:echoes_launcher>)
    endif()
endif()

foreach(notice IN ITEMS LICENSE src/third_party/imgui/LICENSE.txt
        assets/common/fonts/NOTICE.md assets/common/img/NOTICE.md)
    get_filename_component(directory "${notice}" DIRECTORY)
    add_custom_command(TARGET echoes_launcher POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:echoes_launcher>/licenses/recomp-ui/${directory}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${ui}/${notice}" "$<TARGET_FILE_DIR:echoes_launcher>/licenses/recomp-ui/${notice}"
        VERBATIM)
endforeach()
if(EXISTS "${SDL3_DIR}/../licenses/SDL3/LICENSE.txt")
    add_custom_command(TARGET echoes_launcher POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:echoes_launcher>/licenses/SDL3"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SDL3_DIR}/../licenses/SDL3/LICENSE.txt"
            "$<TARGET_FILE_DIR:echoes_launcher>/licenses/SDL3/LICENSE.txt"
        VERBATIM)
endif()
