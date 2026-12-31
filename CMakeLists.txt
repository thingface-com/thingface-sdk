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
    core/src/devui_contract.c
    core/src/devui_conn_contract.c
    core/src/devui_alarms.c
    core/src/devui_schema.c
    core/src/devui_conn_thing.c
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

# The SDK on a computer, Linux and Windows (ports/pc; the hub's 2026-12-22-sdk-de-computador-tarefas.md), with OpenSSL 3.
if(WIN32 AND DEVUI_TOP_LEVEL)
    find_package(OpenSSL 3.0 QUIET)
endif()
option(DEVUI_BUILD_PC "Build the SDK for a computer" ${OPENSSL_FOUND})
if(DEVUI_BUILD_PC)
    find_package(OpenSSL 3.0 REQUIRED)
    find_package(Threads REQUIRED)
    # the core with a computer's room: a send queue of two of the largest messages, and frames of 8 KB
    get_target_property(devui_core_files devui_core SOURCES)
    # the firmware update is the board's (devui_ota)
    list(REMOVE_ITEM devui_core_files core/src/devui_fw.c core/src/devui_ota_engine.c)
    # devui_file: the board's own code, over ports/pc/src/file (the names of the ESP-IDF it uses)
    set_source_files_properties(ports/esp-idf/devui_file/devui_file.c PROPERTIES INCLUDE_DIRECTORIES
                                ${PROJECT_SOURCE_DIR}/ports/pc/src/file)
    option(DEVUI_PC_DIRECT "The direct channel (WebRTC) of the SDK for a computer; C++17" ON)
    if(DEVUI_PC_DIRECT)
        include(third_party/rtc.cmake)
    endif()
    function(devui_pc_library name kind)
        add_library(${name} ${kind} ${devui_core_files} ports/pc/src/devui.c ports/pc/src/contract.c ports/pc/src/thing.c ports/pc/src/wire.c ports/pc/src/crypto.c
                    ports/pc/src/page.c ports/pc/src/store.c ports/pc/src/file/file_shim.c
                    ports/esp-idf/devui_file/devui_file.c ports/esp-idf/devui_file/devui_file_parse.c
                    $<IF:$<BOOL:${WIN32}>,ports/pc/src/os_win.c,ports/pc/src/os_posix.c>)
        target_compile_definitions(${name} PRIVATE DEVUI_CONN_TXQ=272000u DEVUI_CONN_TXBUF=8192u DEVUI_LOCAL_TABS_MAX=8u
                                   DEVUI_DB_PERSIST_MAX=65536u)
        target_include_directories(${name} PUBLIC ports/pc/include ports/esp-idf/devui_file/include core/include
                                   PRIVATE ports/pc/src ports/esp-idf/devui) # devui_why.h, the rule of there
        target_compile_options(${name} PRIVATE "$<$<COMPILE_LANGUAGE:C>:${DEVUI_WARNINGS}>")
        if(DEVUI_PC_DIRECT)
            target_sources(${name} PRIVATE ports/pc/src/direct.cpp)
            target_compile_definitions(${name} PRIVATE DEVUI_DIRECT)
            set_target_properties(${name} PROPERTIES CXX_STANDARD 17 CXX_EXTENSIONS OFF)
            if(kind STREQUAL "SHARED")
                target_link_libraries(${name} PRIVATE devui_rtc)
            else()
                target_link_libraries(${name} PUBLIC devui_rtc)
            endif()
        endif()
    endfunction()
    set(devui_pc_system OpenSSL::SSL OpenSSL::Crypto Threads::Threads)
    if(WIN32)
        list(APPEND devui_pc_system ws2_32 crypt32)
    endif()
    devui_pc_library(devui_pc STATIC)
    target_link_libraries(devui_pc PUBLIC ${devui_pc_system})
    # libdevui.so and devui.dll: only the functions of ports/pc/package/exports.txt leave it (tests/test_pc_api.py keeps the
    # list whole), so the OpenSSL inside never meets the program's own
    option(DEVUI_PC_SHARED "Build the shared library of the SDK for a computer" OFF)
    if(DEVUI_PC_SHARED)
        file(STRINGS core/include/devui/devui_version.h devui_v REGEX "^#define DEVUI_VERSION_(MAJOR|MINOR|PATCH) ")
        string(REGEX REPLACE "[^0-9;]" "" devui_v "${devui_v}")
        string(REPLACE ";" "." devui_v "${devui_v}")
        file(STRINGS ports/pc/package/exports.txt devui_exports)
        devui_pc_library(devui_shared SHARED)
        target_link_libraries(devui_shared PRIVATE ${devui_pc_system})
        target_compile_definitions(devui_shared PRIVATE DEVUI_PC_OWN_OPENSSL)
        set_target_properties(devui_shared PROPERTIES OUTPUT_NAME devui VERSION ${devui_v} SOVERSION 1)
        if(WIN32)
            string(REPLACE ";" "\n    " devui_exports "${devui_exports}")
            file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/devui.def "LIBRARY devui\nEXPORTS\n    ${devui_exports}\n")
            target_sources(devui_shared PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/devui.def)
        else()
            string(REPLACE ";" "; " devui_exports "${devui_exports}")
            file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/devui.map "DEVUI_1 { global: ${devui_exports}; local: *; };\n")
            target_link_options(devui_shared PRIVATE -Wl,--version-script=${CMAKE_CURRENT_BINARY_DIR}/devui.map
                                -Wl,-z,defs -Wl,-z,relro -Wl,-z,now)
            if(DEVUI_PC_DIRECT) # the C++ inside too: nothing of it asked of the program nor of the system
                target_link_options(devui_shared PRIVATE -static-libstdc++ -static-libgcc)
            endif()
        endif()
    endif()
    # a device with a contract from the command line (tools/contract-sim): one object for each version of it
    option(DEVUI_BUILD_CONTRACT_SIM "Build tools/contract-sim" ${DEVUI_BUILD_TESTS})
    if(DEVUI_BUILD_CONTRACT_SIM)
        add_executable(contract_sim tools/contract-sim/contract_sim.c tools/contract-sim/records.c)
        target_include_directories(contract_sim PRIVATE ports/pc/src)
        target_link_libraries(contract_sim PRIVATE devui_pc $<$<BOOL:${UNIX}>:m>)
        target_compile_options(contract_sim PRIVATE ${DEVUI_WARNINGS})
        foreach(v 1 2 3)
            add_library(demo_v${v} OBJECT tools/contract-sim/demo_state.c)
            target_compile_definitions(demo_v${v} PRIVATE DEMO_V=${v})
            target_link_libraries(demo_v${v} PRIVATE devui_pc)
            target_compile_options(demo_v${v} PRIVATE ${DEVUI_WARNINGS})
            target_sources(contract_sim PRIVATE $<TARGET_OBJECTS:demo_v${v}>)
        endforeach()
    endif()
    if(DEVUI_BUILD_TESTS)
        add_subdirectory(tests/pc)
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
    if(TARGET devui_rtc)
        target_compile_options(devui_rtc PRIVATE -fsanitize=fuzzer-no-link,address,undefined -fno-omit-frame-pointer)
        add_executable(fuzz_direct fuzz/fuzz_direct.cpp)
        set_target_properties(fuzz_direct PROPERTIES CXX_STANDARD 17 CXX_EXTENSIONS OFF)
        target_compile_definitions(fuzz_direct PRIVATE DEVUI_DIRECT)
        target_include_directories(fuzz_direct PRIVATE ports/pc/src ports/pc/include core/include)
        target_link_libraries(fuzz_direct PRIVATE devui_rtc)
        target_compile_options(fuzz_direct PRIVATE -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all)
        target_link_options(fuzz_direct PRIVATE -fsanitize=fuzzer,address,undefined)
    endif()
endif()
