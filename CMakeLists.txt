cmake_minimum_required(VERSION 3.16)
project(OpenDVS VERSION 0.1.0 LANGUAGES CXX)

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

# Full module list; only existing files are compiled so the tree stays buildable while
# shm_bridge/aes67_engine are still being written. New files are picked up automatically.
set(OPENDVS_CORE_SOURCES
    src/core/net_socket.cpp
    src/core/ptp_clock.cpp
    src/core/sap_sdp.cpp
    src/core/rtp_audio.cpp
    src/core/shm_bridge.cpp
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
    target_compile_options(opendvs_core PRIVATE /W4)
    target_link_libraries(opendvs_core PUBLIC ws2_32 iphlpapi winmm)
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

if(WIN32 AND OPENDVS_BUILD_WINDOWS_ASIO)
    add_subdirectory(drivers/windows)
endif()

if(OPENDVS_BUILD_TESTS)
    enable_testing()

    add_executable(test_aes67 tests/test_aes67.cpp)
    target_link_libraries(test_aes67 PRIVATE opendvs_core)
    add_test(NAME test_aes67 COMMAND test_aes67)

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

