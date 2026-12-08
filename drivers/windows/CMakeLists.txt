if(NOT WIN32)
    message(FATAL_ERROR "NetAudioVS ASIO driver requires Windows")
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)


if(NOT STEINBERG_ASIO_SDK)
    message(FATAL_ERROR "Set STEINBERG_ASIO_SDK to the extracted Steinberg ASIO SDK directory")
endif()

find_path(ASIO_SDK_COMMON_DIR asio.h
    HINTS "${STEINBERG_ASIO_SDK}/common" "${STEINBERG_ASIO_SDK}/ASIOSDK/common"
    REQUIRED)

add_library(NetAudioVSAsio SHARED asio/NetAudioVSAsioDriver.cpp asio/NetAudioVSAsio.def)
target_include_directories(NetAudioVSAsio PRIVATE
    "${PROJECT_SOURCE_DIR}/include"
    "${ASIO_SDK_COMMON_DIR}")
target_link_libraries(NetAudioVSAsio PRIVATE netaudiovs_core ole32 advapi32 winmm)
target_compile_definitions(NetAudioVSAsio PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(NetAudioVSAsio PRIVATE /W4 /permissive-)
set_target_properties(NetAudioVSAsio PROPERTIES OUTPUT_NAME "NetAudioVS_ASIO")

if(NETAUDIOVS_BUILD_TESTS)
    add_executable(test_asio_driver "${PROJECT_SOURCE_DIR}/tests/test_asio_driver.cpp")
    target_include_directories(test_asio_driver PRIVATE
        "${PROJECT_SOURCE_DIR}/include"
        "${ASIO_SDK_COMMON_DIR}")
    target_link_libraries(test_asio_driver PRIVATE netaudiovs_core ole32)
    target_compile_definitions(test_asio_driver PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    add_test(NAME test_asio_driver
             COMMAND test_asio_driver $<TARGET_FILE:NetAudioVSAsio>)
endif()
