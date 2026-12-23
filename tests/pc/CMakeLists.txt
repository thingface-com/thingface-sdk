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
    target_include_directories(${t} PRIVATE ${PROJECT_SOURCE_DIR}/ports/pc/include)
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
add_executable(driver_pc driver_pc.c)
target_link_libraries(driver_pc PRIVATE devui_pc)
target_compile_options(driver_pc PRIVATE ${DEVUI_WARNINGS})
add_test(NAME pc_sdk COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/tests/test_pc_sdk.py $<TARGET_FILE:driver_pc>)

# the reader of the gateway's frames, alone: wire.c inside the test, the rest of the library beside it
add_executable(test_wire_frames test_wire_frames.c)
target_include_directories(test_wire_frames PRIVATE ${PROJECT_SOURCE_DIR}/ports/pc/src ${PROJECT_SOURCE_DIR}/core/include)
target_link_libraries(test_wire_frames PRIVATE devui_pc)
target_compile_options(test_wire_frames PRIVATE ${DEVUI_WARNINGS})
add_test(NAME pc_frames COMMAND test_wire_frames)

# the direct channel: the program against a page of its own, with the cloud of the tests between them
if(DEVUI_PC_DIRECT)
    add_executable(pagina_rtc pagina_rtc.cpp)
    set_target_properties(pagina_rtc PROPERTIES CXX_STANDARD 17 CXX_EXTENSIONS OFF)
    target_link_libraries(pagina_rtc PRIVATE devui_rtc)
    add_test(NAME pc_direct COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/tests/test_pc_direct.py $<TARGET_FILE:driver_pc>
                                    $<TARGET_FILE:pagina_rtc>)
endif()
