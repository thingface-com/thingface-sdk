# The SDK on a computer (ports/pc).
find_package(Python3 COMPONENTS Interpreter REQUIRED)
enable_language(CXX)

# the public header alone, as C99 and as C++, and against the ESP32's
foreach(t api_pc api_pc_cpp api_pc_cpp17)
    if(t STREQUAL "api_pc")
        add_executable(${t} api_pc.c)
    else()
        add_executable(${t} api_pc_cpp.cpp)
        # the two ends: the default one of the Microsoft compiler is 14
        if(t STREQUAL "api_pc_cpp")
            set_target_properties(${t} PROPERTIES CXX_STANDARD 11 CXX_EXTENSIONS OFF)
        else()
            set_target_properties(${t} PROPERTIES CXX_STANDARD 17 CXX_EXTENSIONS OFF)
        endif()
    endif()
    target_include_directories(${t} PRIVATE ${PROJECT_SOURCE_DIR}/ports/pc/include ${PROJECT_SOURCE_DIR}/core/include)
    add_test(NAME ${t} COMMAND ${t})
endforeach()
target_compile_options(api_pc PRIVATE ${DEVUI_WARNINGS})
add_test(NAME pc_api COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/tests/test_pc_api.py)

# the service's roots and keys in it are the ones of the ESP-IDF component; needs Python's cryptography
add_test(NAME pc_trust COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/tools/pc_trust.py --check)

# the system layer and the data folder, with programs killed in the middle
add_executable(test_pc_os test_pc_os.c)
target_include_directories(test_pc_os PRIVATE ${PROJECT_SOURCE_DIR}/ports/pc/src)
target_link_libraries(test_pc_os PRIVATE devui_pc)
target_compile_options(test_pc_os PRIVATE ${DEVUI_WARNINGS})
add_test(NAME pc_store COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/tests/test_pc_store.py $<TARGET_FILE:test_pc_os>)

# the whole SDK against a cloud of the tests
add_executable(driver_pc driver_pc.c ${PROJECT_SOURCE_DIR}/tests/contract/more_things.c)
set_target_properties(driver_pc PROPERTIES C_STANDARD 11)
target_include_directories(driver_pc PRIVATE ${PROJECT_SOURCE_DIR}/tests/contract)
target_link_libraries(driver_pc PRIVATE devui_pc $<$<BOOL:${UNIX}>:m>)
target_compile_options(driver_pc PRIVATE ${DEVUI_WARNINGS})
if(NOT DEVUI_PC_DIRECT)
    target_compile_definitions(driver_pc PRIVATE SEM_CANAL_DIRETO)
endif()
add_test(NAME pc_sdk COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/tests/test_pc_sdk.py $<TARGET_FILE:driver_pc>)
# that cloud itself, in what only a board asks of it
add_test(NAME nuvem COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/tests/test_nuvem.py)
# and a program with a schema as a person writes one, in each language: the scenarios casa_em_* look for them beside driver_pc
foreach(t casa_pc_c casa_pc_cpp)
    if(t STREQUAL "casa_pc_c")
        add_executable(${t} casa_pc.c)
        set_target_properties(${t} PROPERTIES C_STANDARD 11)
        target_compile_options(${t} PRIVATE ${DEVUI_WARNINGS})
    else()
        add_executable(${t} casa_pc.cpp)
        set_target_properties(${t} PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
        target_compile_options(${t} PRIVATE $<IF:$<BOOL:${MSVC}>,/W4,-Wall$<SEMICOLON>-Wextra>)
    endif()
    target_include_directories(${t} PRIVATE ${PROJECT_SOURCE_DIR}/tests/contract)
    target_link_libraries(${t} PRIVATE devui_pc $<$<BOOL:${UNIX}>:m>)
    if(MSVC)
        target_compile_options(${t} PRIVATE /utf-8)
    endif()
    add_dependencies(driver_pc ${t})
endforeach()

# and in Rust, which builds the SDK by itself (bindings/rust/devui-pc): bindings/rust/casa; skipped (77) with no cargo
set(devui_rust_env)
if(WIN32 OR OPENSSL_ROOT_DIR)
    get_filename_component(devui_openssl "${OPENSSL_INCLUDE_DIR}" DIRECTORY)
    set(devui_rust_env "OPENSSL_DIR=${devui_openssl}")
endif()
add_test(NAME rust_casa COMMAND ${CMAKE_COMMAND} -E env ${devui_rust_env} ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tests/test_rust.py
         ${PROJECT_BINARY_DIR}/tests/cargo casa)
set_tests_properties(rust_casa PROPERTIES SKIP_RETURN_CODE 77 RESOURCE_LOCK devui_cargo)

# the binary contract by its simulator (tools/contract-sim), the samples in a file of the program included
if(DEVUI_BUILD_CONTRACT_SIM)
    add_test(NAME contract_sim COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/tests/test_contract_sim.py $<TARGET_FILE:contract_sim>)
endif()

# the reader of the gateway's frames, alone: wire.c inside the test, the rest of the library beside it
add_executable(test_wire_frames test_wire_frames.c)
target_include_directories(test_wire_frames PRIVATE ${PROJECT_SOURCE_DIR}/ports/pc/src ${PROJECT_SOURCE_DIR}/core/include)
target_link_libraries(test_wire_frames PRIVATE devui_pc)
target_compile_options(test_wire_frames PRIVATE ${DEVUI_WARNINGS})
add_test(NAME pc_frames COMMAND test_wire_frames)

# the history's events with no room left, alone: devui.c inside the test, built as in the library
add_executable(test_pc_history test_pc_history.c)
target_include_directories(test_pc_history PRIVATE ${PROJECT_SOURCE_DIR}/ports/pc/src ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui)
target_compile_definitions(test_pc_history PRIVATE $<TARGET_PROPERTY:devui_pc,COMPILE_DEFINITIONS> HISTORY_ROOM=900u)
target_link_libraries(test_pc_history PRIVATE devui_pc)
target_compile_options(test_pc_history PRIVATE ${DEVUI_WARNINGS})
add_test(NAME pc_history COMMAND test_pc_history)

# the direct channel: the program against a page of its own, with the cloud of the tests between them
if(DEVUI_PC_DIRECT)
    add_executable(pagina_rtc pagina_rtc.cpp)
    set_target_properties(pagina_rtc PROPERTIES CXX_STANDARD 17 CXX_EXTENSIONS OFF)
    target_link_libraries(pagina_rtc PRIVATE devui_rtc)
    # the library's own races, alone and forced: the order of the messages, and a connection that closes with something to go
    foreach(t order close)
        add_executable(test_rtc_${t} test_rtc_${t}.cpp)
        set_target_properties(test_rtc_${t} PROPERTIES CXX_STANDARD 17 CXX_EXTENSIONS OFF)
        target_include_directories(test_rtc_${t} PRIVATE $<TARGET_PROPERTY:devui_rtc,INCLUDE_DIRECTORIES>)
        target_compile_definitions(test_rtc_${t} PRIVATE $<$<BOOL:${WIN32}>:NOMINMAX>)
        target_link_libraries(test_rtc_${t} PRIVATE devui_rtc)
        add_test(NAME pc_rtc_${t} COMMAND test_rtc_${t})
    endforeach()
    add_test(NAME pc_direct COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/tests/test_pc_direct.py $<TARGET_FILE:driver_pc>
                                    $<TARGET_FILE:pagina_rtc>)
endif()
