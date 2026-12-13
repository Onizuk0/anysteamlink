cmake_minimum_required(VERSION 3.22)
project(anysteamlink LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
pkg_check_modules(SDL2_TTF REQUIRED IMPORTED_TARGET SDL2_ttf)
find_package(PNG REQUIRED)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavcodec libavutil libswscale)
pkg_check_modules(OPUS REQUIRED IMPORTED_TARGET opus)
find_package(ZLIB REQUIRED)
if(WIN32)
    add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX SDL_MAIN_HANDLED _WIN32_WINNT=0x0A00)
else()
    pkg_check_modules(PULSE REQUIRED IMPORTED_TARGET libpulse)
    pkg_check_modules(PIPEWIRE REQUIRED IMPORTED_TARGET libpipewire-0.3)
    pkg_check_modules(DBUS REQUIRED IMPORTED_TARGET dbus-1)
    pkg_check_modules(X11 REQUIRED IMPORTED_TARGET x11 xext)
endif()

add_library(steamproto STATIC
    third_party/protobuf-c/protobuf-c/protobuf-c.c
    third_party/steamproto/protobuf/discovery.pb-c.c
    third_party/steamproto/protobuf/remoteplay.pb-c.c
    third_party/steamproto/protobuf/hiddevices.pb-c.c
    third_party/steamproto/protobuf/mobile_touch.pb-c.c
    third_party/steamproto/crc32c.c
    third_party/steamproto/crypto/impl_mbedtls.c
)
target_include_directories(steamproto PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/protobuf-c
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/protobuf-c/protobuf-c
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/steamproto
)
target_compile_definitions(steamproto PRIVATE MBEDTLS_ALLOW_PRIVATE_ACCESS)
if(WIN32)
    find_package(MbedTLS 3 CONFIG REQUIRED)
    target_link_libraries(steamproto PUBLIC MbedTLS::mbedcrypto)
else()
    target_link_libraries(steamproto PUBLIC mbedtls mbedx509 mbedcrypto)
endif()

option(ASL_ENABLE_PYROWAVE "Build with Vulkan PyroWave video codec" ON)
if(ASL_ENABLE_PYROWAVE AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/pyrowave/Granite/CMakeLists.txt")
    set(GRANITE_VULKAN_SHADER_MANAGER_RUNTIME_COMPILER OFF CACHE BOOL "" FORCE)
    set(GRANITE_SHADER_COMPILER_OPTIMIZE OFF CACHE BOOL "" FORCE)
    set(GRANITE_POSITION_INDEPENDENT ON CACHE BOOL "" FORCE)
    set(GRANITE_SHIPPING ON CACHE BOOL "" FORCE)
    set(GRANITE_VULKAN_SPIRV_CROSS OFF CACHE BOOL "" FORCE)
    set(GRANITE_VULKAN_SYSTEM_HANDLES OFF CACHE BOOL "" FORCE)
    set(GRANITE_RENDERER OFF CACHE BOOL "" FORCE)
    set(GRANITE_VULKAN_FOSSILIZE OFF CACHE BOOL "" FORCE)
    set(GRANITE_VULKAN_DXGI_INTEROP OFF CACHE BOOL "" FORCE)
    set(GRANITE_RENDERDOC_CAPTURE OFF CACHE BOOL "" FORCE)
    set(GRANITE_PLATFORM "null" CACHE STRING "" FORCE)
    set(GRANITE_FFMPEG OFF CACHE BOOL "" FORCE)
    set(GRANITE_FFMPEG_VULKAN OFF CACHE BOOL "" FORCE)
    add_subdirectory(third_party/pyrowave/Granite EXCLUDE_FROM_ALL)
    add_subdirectory(third_party/pyrowave EXCLUDE_FROM_ALL)
    add_library(pyrowave_c STATIC
        third_party/pyrowave/pyrowave_c.cpp
        third_party/pyrowave/Granite/video/scaler.cpp
    )
    target_include_directories(pyrowave_c
        PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pyrowave
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pyrowave/shaders
                ${CMAKE_CURRENT_SOURCE_DIR}/third_party/pyrowave/Granite/video
    )
    target_link_libraries(pyrowave_c PUBLIC granite-volk-headers PRIVATE pyrowave granite-vulkan granite-math)
    if(NOT WIN32)
        target_link_libraries(pyrowave_c PRIVATE pthread)
    endif()
    set_target_properties(pyrowave_c PROPERTIES POSITION_INDEPENDENT_CODE ON)
    set(ASL_HAS_PYROWAVE TRUE)
else()
    set(ASL_HAS_PYROWAVE FALSE)
endif()

add_library(asl_core STATIC
    src/core/config.cpp
    src/audio/audio.cpp
    src/audio/remote_microphone.cpp
    src/input/remote_pad.cpp
    src/input/mobile_touch.cpp
    src/input/remote_input.cpp
    src/protocol/auth.cpp
    src/protocol/negotiation.cpp
    src/protocol/discovery_server.cpp
    src/protocol/transport.cpp
    src/protocol/udp_session.cpp
    src/video/ffmpeg_encoder.cpp
    src/video/pyrowave_encoder.cpp
    src/video/hdr.cpp
)
target_include_directories(asl_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(asl_core PUBLIC
    steamproto
    PkgConfig::FFMPEG
    PkgConfig::OPUS
    ZLIB::ZLIB
)
if(WIN32)
    target_sources(asl_core PRIVATE src/windows/platform.cpp src/windows/virtual_pad.cpp)
    target_link_libraries(asl_core PUBLIC ws2_32 ole32 uuid gdi32 user32 d3d11 dxgi cfgmgr32 PkgConfig::SDL2)
else()
    target_sources(asl_core PRIVATE
        src/input/linux_uinput.cpp
        src/audio/pulse_monitor.cpp
        src/protocol/search_probe.cpp
        src/protocol/lan_discovery.cpp
        src/protocol/discovery_process.cpp
        src/video/linux_capture.cpp
        src/video/nvfbc_capture.cpp
    )
    target_link_libraries(asl_core PUBLIC
        PkgConfig::PULSE
        PkgConfig::PIPEWIRE
        PkgConfig::DBUS
        PkgConfig::X11
        pthread
    )
    find_path(NVFBC_INCLUDE_DIR NvFBC.h)
    if(NVFBC_INCLUDE_DIR)
        target_include_directories(asl_core PRIVATE "${NVFBC_INCLUDE_DIR}")
        target_compile_definitions(asl_core PUBLIC ASL_HAVE_NVFBC=1)
        target_link_libraries(asl_core PRIVATE ${CMAKE_DL_LIBS})
    endif()
    include(CheckCXXSourceCompiles)
    set(CMAKE_REQUIRED_INCLUDES "${PIPEWIRE_INCLUDE_DIRS}")
    check_cxx_source_compiles("
        #include <spa/param/video/raw.h>
        int main() { return SPA_VIDEO_TRANSFER_SMPTE2084 == SPA_VIDEO_TRANSFER_UNKNOWN; }"
        ASL_HAVE_SPA_PQ)
    unset(CMAKE_REQUIRED_INCLUDES)
    if(ASL_HAVE_SPA_PQ)
        target_compile_definitions(asl_core PRIVATE ASL_HAVE_SPA_PQ=1)
    endif()
endif()
target_compile_options(asl_core PRIVATE -Wall -Wextra)
if(ASL_HAS_PYROWAVE)
    target_compile_definitions(asl_core PUBLIC ASL_HAS_PYROWAVE=1)
    target_link_libraries(asl_core PUBLIC pyrowave_c)
endif()

add_library(asl_ui STATIC src/ui/host_ui.cpp src/ui/host_ui_pages.cpp src/ui/host_ui_painter.cpp)
if(WIN32)
    target_sources(asl_ui PRIVATE src/ui/system_tray_win.cpp)
else()
    target_sources(asl_ui PRIVATE src/ui/system_tray_linux.cpp)
endif()
target_link_libraries(asl_ui PUBLIC asl_core PkgConfig::SDL2 PkgConfig::SDL2_TTF PNG::PNG)
target_compile_options(asl_ui PRIVATE -Wall -Wextra)
add_executable(anysteamlink src/main.cpp)
target_link_libraries(anysteamlink PRIVATE asl_ui)
if(WIN32)
    target_sources(anysteamlink PRIVATE packaging/windows/app.rc)
    target_sources(asl_ui PRIVATE src/windows/ui.cpp)
    target_link_libraries(asl_ui PUBLIC comdlg32 shell32 advapi32 iphlpapi)
    set_target_properties(anysteamlink PROPERTIES OUTPUT_NAME AnySteamLink WIN32_EXECUTABLE TRUE)

    add_executable(asl-discovery-svc
        src/windows/discovery_service.cpp
        src/protocol/search_probe.cpp
        third_party/protobuf-c/protobuf-c/protobuf-c.c
        third_party/steamproto/protobuf/discovery.pb-c.c
    )
    target_include_directories(asl-discovery-svc PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/protobuf-c
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/protobuf-c/protobuf-c
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/steamproto
    )
    target_link_libraries(asl-discovery-svc PRIVATE ws2_32 iphlpapi advapi32 shell32)
    target_link_options(asl-discovery-svc PRIVATE -municode -static -static-libstdc++ -static-libgcc)
    target_compile_options(asl-discovery-svc PRIVATE -Wall -Wextra)
endif()
add_custom_target(asl_ui_assets
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${PROJECT_SOURCE_DIR}/assets" "${PROJECT_BINARY_DIR}/assets")
add_dependencies(anysteamlink asl_ui_assets)
target_compile_options(anysteamlink PRIVATE -Wall -Wextra)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Keep file capabilities intact when only the main application's sources change.
    add_executable(asl-discovery src/discovery_helper.cpp src/protocol/search_probe.cpp)
    target_include_directories(asl-discovery PRIVATE src)
    target_link_libraries(asl-discovery PRIVATE steamproto)
    add_custom_command(TARGET asl-discovery POST_BUILD
        COMMAND chmod 700 "$<TARGET_FILE:asl-discovery>" VERBATIM)
    add_dependencies(anysteamlink asl-discovery)
    target_compile_options(asl-discovery PRIVATE -Wall -Wextra)
endif()

include(CTest)
if(BUILD_TESTING AND NOT WIN32)
    if(TARGET asl-discovery)
        add_executable(asl_receiver_fixture tests/discovery_receiver.cpp)
        target_include_directories(asl_receiver_fixture PRIVATE src)
        add_executable(asl_discovery_process_test tests/discovery_process_test.cpp)
        target_link_libraries(asl_discovery_process_test PRIVATE asl_core)
        target_link_options(asl_discovery_process_test PRIVATE -Wl,--wrap=posix_spawn,--wrap=getxattr)
        add_dependencies(asl_discovery_process_test asl-discovery asl_receiver_fixture)
        add_test(NAME discovery_process COMMAND asl_discovery_process_test $<TARGET_FILE:asl_receiver_fixture>)
        set_tests_properties(discovery_process PROPERTIES TIMEOUT 10)
    endif()
    add_executable(asl_discovery_test tests/discovery_test.cpp)
    target_link_libraries(asl_discovery_test PRIVATE asl_core)
    add_test(NAME discovery_probe COMMAND asl_discovery_test)
    set(asl_udp_wrap -Wl,--wrap=socket,--wrap=bind,--wrap=setsockopt,--wrap=sendto,--wrap=recvfrom,--wrap=close)
    add_executable(asl_connect_test tests/session_connect_test.cpp tests/memory_udp.cpp)
    target_link_libraries(asl_connect_test PRIVATE asl_core)
    target_link_options(asl_connect_test PRIVATE ${asl_udp_wrap})
    add_test(NAME session_connect_ack COMMAND asl_connect_test)
    set_tests_properties(session_connect_ack PROPERTIES TIMEOUT 10)
    add_executable(asl_pin_change_test tests/pin_change_test.cpp tests/memory_udp.cpp)
    target_link_libraries(asl_pin_change_test PRIVATE asl_core)
    target_link_options(asl_pin_change_test PRIVATE ${asl_udp_wrap})
    add_test(NAME pin_change COMMAND asl_pin_change_test)
    set_tests_properties(pin_change PROPERTIES TIMEOUT 10)
    add_executable(asl_auth_test tests/auth_test.cpp)
    target_link_libraries(asl_auth_test PRIVATE asl_core)
    add_test(NAME auth_and_storage COMMAND asl_auth_test)
    add_executable(asl_audio_test tests/audio_test.cpp)
    target_link_libraries(asl_audio_test PRIVATE asl_core)
    add_test(NAME opus_audio COMMAND asl_audio_test)
    add_executable(asl_monitor_test tests/monitor_test.cpp)
    target_link_libraries(asl_monitor_test PRIVATE asl_core)
    add_test(NAME desktop_audio_monitor COMMAND asl_monitor_test)
    set_tests_properties(desktop_audio_monitor PROPERTIES TIMEOUT 5)
    add_executable(asl_pad_test tests/pad_test.cpp)
    target_link_libraries(asl_pad_test PRIVATE asl_core)
    add_test(NAME remote_hid COMMAND asl_pad_test)
    add_executable(asl_touch_test tests/mobile_touch_test.cpp)
    target_link_libraries(asl_touch_test PRIVATE asl_core)
    add_test(NAME mobile_touch COMMAND asl_touch_test)
    add_executable(asl_uinput_test tests/uinput_test.cpp)
    target_link_libraries(asl_uinput_test PRIVATE asl_core)
    target_link_options(asl_uinput_test PRIVATE -Wl,--wrap=open,--wrap=ioctl,--wrap=read,--wrap=write,--wrap=close)
    add_test(NAME linux_input COMMAND asl_uinput_test)
    add_executable(asl_transport_test tests/transport_test.cpp)
    target_link_libraries(asl_transport_test PRIVATE asl_core)
    add_test(NAME transport COMMAND asl_transport_test)
    add_executable(asl_negotiation_test tests/negotiation_test.cpp)
    target_link_libraries(asl_negotiation_test PRIVATE asl_core)
    add_test(NAME video_negotiation COMMAND asl_negotiation_test)
    add_executable(asl_settings_test tests/settings_test.cpp tests/memory_udp.cpp)
    target_link_libraries(asl_settings_test PRIVATE asl_ui)
    add_dependencies(asl_settings_test asl_ui_assets)
    target_link_options(asl_settings_test PRIVATE ${asl_udp_wrap})
    add_test(NAME video_settings COMMAND asl_settings_test)
    set_tests_properties(video_settings PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy" TIMEOUT 10)
    add_executable(asl_encoder_test tests/encoder_test.cpp)
    target_link_libraries(asl_encoder_test PRIVATE asl_core)
    add_test(NAME software_h264 COMMAND asl_encoder_test 1)
    add_test(NAME software_hevc COMMAND asl_encoder_test 2)
    add_test(NAME software_av1 COMMAND asl_encoder_test 3)
    add_test(NAME vulkan_pyrowave COMMAND asl_encoder_test 4)
    set_tests_properties(software_h264 software_hevc software_av1 vulkan_pyrowave PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 20)
endif()
