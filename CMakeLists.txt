cmake_minimum_required(VERSION 3.16)
# The version lives in core/include/devui/devui_version.h only.
project(thingface_sdk LANGUAGES C)

# The core is plain C99 with no platform headers; ports (ESP-IDF, POSIX) live outside it.
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Tests build only when the SDK is the top-level project, never inside a firmware build.
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    set(DEVUI_TOP_LEVEL ON)
else()
    set(DEVUI_TOP_LEVEL OFF)
endif()
option(DEVUI_BUILD_TESTS "Build the SDK tests" ${DEVUI_TOP_LEVEL})
option(DEVUI_WERROR "Treat warnings as errors" ${DEVUI_TOP_LEVEL})

if(MSVC)
    set(DEVUI_WARNINGS /W4)
    if(DEVUI_WERROR)
        list(APPEND DEVUI_WARNINGS /WX)
    endif()
else()
    set(DEVUI_WARNINGS -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wstrict-prototypes)
    if(DEVUI_WERROR)
        list(APPEND DEVUI_WARNINGS -Werror)
    endif()
endif()

add_library(devui_core
    core/src/devui_version.c
    core/src/devui_proto.c
    core/src/devui_rx.c
    core/src/devui_backoff.c
    core/src/devui_conn.c
    core/src/devui_quota.c
    core/src/devui_cb.c
    core/src/devui_order.c
    core/src/devui_trust.c
    core/src/devui_owner.c
    core/src/devui_local.c
    core/src/devui_local_page.c
    core/src/devui_local_lib.c
    core/src/devui_noise.c
    core/src/devui_vault.c
    # the firmware update (P87): only the component devui_ota builds them into a firmware
    core/src/devui_fw.c
    core/src/devui_ota_engine.c
)
target_include_directories(devui_core PUBLIC core/include)
target_compile_options(devui_core PRIVATE ${DEVUI_WARNINGS})

if(DEVUI_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# POSIX port and the fake device (T1.5): Linux and macOS with OpenSSL 3.
if(UNIX AND DEVUI_TOP_LEVEL)
    find_package(OpenSSL 3.0)
endif()
option(DEVUI_BUILD_POSIX "Build the POSIX port and the fake device" ${OPENSSL_FOUND})
if(DEVUI_BUILD_POSIX)
    find_package(OpenSSL 3.0 REQUIRED)
    add_library(devui_posix ports/posix/devui_posix.c ports/posix/devui_posix_vault.c)
    target_include_directories(devui_posix PUBLIC ports/posix/include)
    target_link_libraries(devui_posix PUBLIC devui_core OpenSSL::SSL OpenSSL::Crypto)
    target_compile_options(devui_posix PRIVATE ${DEVUI_WARNINGS})
    add_executable(fake_device tools/fake_device.c)
    target_link_libraries(fake_device PRIVATE devui_posix)
    target_compile_options(fake_device PRIVATE ${DEVUI_WARNINGS})
    # A board of the local mode on the PC (F3 T9.2, spec §13g), for the end-to-end proof with a browser
    # (tools/local-e2e): the core's devui_local.c behind an HTTP and WebSocket server of its own, with the LED example's
    # bundle, the same the cloud serves.
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_FOUND)
        include(${PROJECT_SOURCE_DIR}/cmake/DevuiBundle.cmake)
        add_executable(local_device tools/local_device.c)
        target_link_libraries(local_device PRIVATE devui_core OpenSSL::Crypto)
        target_compile_options(local_device PRIVATE ${DEVUI_WARNINGS})
        devui_add_bundle(local_device ${PROJECT_SOURCE_DIR}/examples/led/web --product devui-led --version 0.0.1)
    endif()
endif()

# libFuzzer target (T1.6); clang only. The core gets the same instrumentation, so coverage reaches it.
option(DEVUI_BUILD_FUZZ "Build the libFuzzer targets (clang)" OFF)
if(DEVUI_BUILD_FUZZ)
    set(DEVUI_FUZZ_FLAGS -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
    target_compile_options(devui_core PRIVATE ${DEVUI_FUZZ_FLAGS})
    add_executable(fuzz_rx fuzz/fuzz_rx.c tests/sha256.c)
    target_link_libraries(fuzz_rx PRIVATE devui_core)
    target_compile_options(fuzz_rx PRIVATE -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all)
    target_link_options(fuzz_rx PRIVATE -fsanitize=fuzzer,address,undefined)
endif()
