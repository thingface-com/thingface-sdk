# main/ca.pem holds the roots of the gateway of sdkconfig.local (test or staging); git ignores it. Empty, the firmware
# trusts the roots of its build (as examples/ola).
if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/ca.pem")
    file(WRITE "${CMAKE_CURRENT_LIST_DIR}/ca.pem" "")
endif()
idf_component_register(SRCS "main.c" "thermostat.c"
                       PRIV_REQUIRES devui comum esp_app_format esp_system esp_timer esp_wifi nvs_flash
                       EMBED_TXTFILES "ca.pem")
devui_add_bundle(${COMPONENT_LIB} "${CMAKE_CURRENT_LIST_DIR}/../web" --product devui-contrato --version 0.1.0)
# climate_contract.h (the board's) and web/climate_contract.js (the page's) come from contract/climate.v1.json, by
# `devui contract gen` (README.md). They are in the repository, so the build needs nothing more; an old one stops it here.
find_package(Python3 COMPONENTS Interpreter)
set(sdk "${CMAKE_CURRENT_LIST_DIR}/../../..")
if(NOT CMAKE_BUILD_EARLY_EXPANSION AND Python3_Interpreter_FOUND)
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${sdk}/tools/devui.py" contract gen
                            "${CMAKE_CURRENT_LIST_DIR}/../contract/climate.v1.json" --c climate_contract.h
                            --js ../web/climate_contract.js --check
                    WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}" RESULT_VARIABLE old OUTPUT_VARIABLE out ERROR_VARIABLE out)
    if(NOT old EQUAL 0)
        message(FATAL_ERROR "contract/climate.v1.json changed: run devui contract gen again (README.md)\n${out}")
    endif()
endif()
