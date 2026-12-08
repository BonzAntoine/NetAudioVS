cmake_minimum_required(VERSION 3.16)
project(OpenDVS VERSION 0.3.11 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Minimum macOS version")
    # The HAL plug-in is loaded inside coreaudiod's driver-service process, which on Apple
    # Silicon is arm64 only. A thin x86_64 plug-in therefore cannot be loaded there, so build
    # both slices by default (Rosetta does not translate a dylib into an arm64 process).
    if(NOT CMAKE_OSX_ARCHITECTURES)
        set(CMAKE_OSX_ARCHITECTURES "x86_64;arm64" CACHE STRING "Target architectures" FORCE)
    endif()
endif()
option(OPENDVS_BUILD_TESTS "Build unit tests" ON)
option(OPENDVS_BUILD_MACOS_DRIVER "Build macOS CoreAudio HAL AudioServerPlugIn" ON)
option(OPENDVS_BUILD_WINDOWS_ASIO "Build Windows ASIO DLL (requires STEINBERG_ASIO_SDK)" OFF)
option(OPENDVS_BUILD_WINDOWS_UI "Build the Windows control panel app" ON)
option(OPENDVS_STATIC_RUNTIME "Link MSVC C/C++ runtime statically (/MT) for portable Windows distribution" ON)
if(MSVC AND OPENDVS_STATIC_RUNTIME)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
if(OPENDVS_BUILD_TESTS)
    enable_testing()
endif()
# Full module list; only existing files are compiled so the tree stays buildable while
# shm_bridge/aes67_engine are still being written. New files are picked up automatically.
set(OPENDVS_CORE_SOURCES
    src/core/net_socket.cpp
    src/core/ptp_clock.cpp
    src/core/sap_sdp.cpp
    src/core/rtp_audio.cpp
    src/core/shm_bridge.cpp
    src/core/wdm_bridge.cpp
    src/core/wasapi_bridge.cpp
    src/core/aes67_engine.cpp
)
set(OPENDVS_CORE_AVAILABLE)
foreach(_src IN LISTS OPENDVS_CORE_SOURCES)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_src}")
        list(APPEND OPENDVS_CORE_AVAILABLE "${_src}")
    else()
        message(STATUS "opendvs_core: skipping not-yet-written ${_src}")
    endif()
endforeach()
add_library(opendvs_core STATIC ${OPENDVS_CORE_AVAILABLE})
target_include_directories(opendvs_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
if(MSVC)
    target_compile_options(opendvs_core PRIVATE /W4 /utf-8)
    target_link_libraries(opendvs_core PUBLIC ws2_32 iphlpapi winmm ole32 avrt uuid)
    target_compile_definitions(opendvs_core PUBLIC _WIN32_WINNT=0x0A00 WIN32_LEAN_AND_MEAN NOMINMAX)
else()
    target_compile_options(opendvs_core PRIVATE -Wall -Wextra -Wpedantic)
    find_package(Threads REQUIRED)
    target_link_libraries(opendvs_core PUBLIC Threads::Threads)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/cli/main.cpp")
    add_executable(opendvs
        src/cli/main.cpp
    )
    target_link_libraries(opendvs PRIVATE opendvs_core)
else()
    message(STATUS "opendvs: skipping CLI target (src/cli/main.cpp not written yet)")
endif()
if(APPLE AND OPENDVS_BUILD_MACOS_DRIVER AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/drivers/macos_hal/OpenDVSPlugIn.cpp")
    add_library(OpenDVSDriver MODULE
        drivers/macos_hal/OpenDVSPlugIn.cpp
    )
    target_include_directories(OpenDVSDriver PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
    )
    set_target_properties(OpenDVSDriver PROPERTIES
        BUNDLE TRUE
        BUNDLE_EXTENSION "driver"
        OUTPUT_NAME "OpenDVS"
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/drivers/macos_hal/Info.plist"
    )
    target_compile_options(OpenDVSDriver PRIVATE -Wall -Wextra)
    target_link_libraries(OpenDVSDriver PRIVATE
        opendvs_core
        "-framework CoreFoundation"
        "-framework CoreAudio"
    )
endif()
if(WIN32 AND OPENDVS_BUILD_WINDOWS_UI AND TARGET opendvs)
    set(OPENDVS_UI_SOURCES apps/windows/main.cpp)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/apps/windows/OpenDVS.rc" AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/apps/windows/OpenDVS.ico")
        list(APPEND OPENDVS_UI_SOURCES apps/windows/OpenDVS.rc)
    endif()
    add_executable(OpenDVSControl WIN32 ${OPENDVS_UI_SOURCES})
    target_link_libraries(OpenDVSControl PRIVATE opendvs_core comctl32)
    target_compile_definitions(OpenDVSControl PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(OpenDVSControl PRIVATE /W4 /permissive- /utf-8)

    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/installer/windows/wdm_setup.cpp")
        add_executable(opendvs_wdm_setup installer/windows/wdm_setup.cpp)
        target_link_libraries(opendvs_wdm_setup PRIVATE setupapi newdev)
        target_compile_options(opendvs_wdm_setup PRIVATE /W4 /permissive- /utf-8)
        set_target_properties(opendvs_wdm_setup PROPERTIES LINK_FLAGS "/MANIFESTUAC:\"level='requireAdministrator' uiAccess='false'\"")
    endif()

    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/installer/windows/installer_ui.cpp")
        set(OPENDVS_SETUP_UI_SOURCES installer/windows/installer_ui.cpp)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/installer/windows/OpenDVS_ui.rc" AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/installer/windows/OpenDVS.ico")
            list(APPEND OPENDVS_SETUP_UI_SOURCES installer/windows/OpenDVS_ui.rc)
        endif()
        add_executable(opendvs_setup_ui WIN32 ${OPENDVS_SETUP_UI_SOURCES})
        target_link_libraries(opendvs_setup_ui PRIVATE comctl32 shell32 advapi32 ole32)
        target_compile_options(opendvs_setup_ui PRIVATE /W4 /permissive- /utf-8)
        set_target_properties(opendvs_setup_ui PROPERTIES LINK_FLAGS "/MANIFESTUAC:\"level='requireAdministrator' uiAccess='false'\"")
    endif()
endif()
if(WIN32 AND OPENDVS_BUILD_WINDOWS_ASIO)
    add_subdirectory(drivers/windows)
endif()
if(OPENDVS_BUILD_TESTS)
    enable_testing()
    add_executable(test_aes67 tests/test_aes67.cpp)
    target_link_libraries(test_aes67 PRIVATE opendvs_core)
    add_test(NAME test_aes67 COMMAND test_aes67)
    if(WIN32 AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_wdm_contract.cpp")
        add_executable(test_wdm_contract tests/test_wdm_contract.cpp)
        target_link_libraries(test_wdm_contract PRIVATE opendvs_core)
        add_test(NAME test_wdm_contract COMMAND test_wdm_contract)
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_wasapi_bridge.cpp")
        add_executable(test_wasapi_bridge tests/test_wasapi_bridge.cpp)
        target_link_libraries(test_wasapi_bridge PRIVATE opendvs_core)
        add_test(NAME test_wasapi_bridge COMMAND test_wasapi_bridge)
    endif()
    # Loads the built HAL plug-in in-process, so the driver is verified without sudo install.
    if(TARGET OpenDVSDriver)
        add_executable(test_hal_plugin tests/test_hal_plugin.cpp)
        target_link_libraries(test_hal_plugin PRIVATE
            opendvs_core
            "-framework CoreFoundation"
            "-framework CoreAudio"
            ${CMAKE_DL_LIBS}
        )
        add_test(NAME test_hal_plugin COMMAND test_hal_plugin $<TARGET_FILE:OpenDVSDriver>)
    endif()
endif()
