# The SDK as an ESP-IDF component: the C99 core (core/) and the port (devui_esp.c), with the public API in devui.h.
# In the repository the core, cmake/ and tools/ are three levels up; in the package for the ESP Component Registry
# (tools/pack_component.py, F1 T2.14) they sit beside this file.
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/core/src")
    set(sdk "${CMAKE_CURRENT_LIST_DIR}")
else()
    set(sdk "${CMAKE_CURRENT_LIST_DIR}/../../..")
endif()
set(core "${sdk}/core")
idf_component_register(
    SRCS "${core}/src/devui_backoff.c" "${core}/src/devui_conn.c" "${core}/src/devui_proto.c" "${core}/src/devui_rx.c"
         "${core}/src/devui_version.c" "${core}/src/devui_quota.c" "${core}/src/devui_cb.c"
         "${core}/src/devui_order.c" "${core}/src/devui_trust.c" "${core}/src/devui_owner.c"
         "${core}/src/devui_local.c" "${core}/src/devui_local_page.c" "${core}/src/devui_local_lib.c"
         "devui_esp.c" "devui_esp_local.c" "devui_esp_x25519.c"
         "${core}/src/devui_noise.c" "${core}/src/devui_vault.c" "${core}/src/devui_contract.c"
         "${core}/src/devui_conn_contract.c" "${core}/src/devui_schema.c" "${core}/src/devui_conn_thing.c"
         "${core}/src/devui_alarms.c"
    INCLUDE_DIRS "include" "${core}/include"
    REQUIRES esp_common
    PRIV_REQUIRES esp_timer esp_event esp_netif esp_wifi nvs_flash mbedtls bootloader_support esp_system efuse esp_app_format
                  esp_partition esp_security
                  esp_websocket_client tcp_transport lwip heap esp_http_server
    LDFRAGMENTS "linker.lf")
# The clock floor starts at the build date (scope §6.5, F1 T2.12), in seconds since 1970: the SDK's newest commit, or
# SOURCE_DATE_EPOCH at most a day after it, or the PC's clock with no commit date (cmake/DevuiBuildEpoch.cmake). A
# build directory configured earlier keeps an older date, which only makes the floor lower: never a refused
# legitimate certificate.
include("${sdk}/cmake/DevuiBuildEpoch.cmake")
devui_build_epoch(devui_build_epoch "${sdk}")
target_compile_definitions(${COMPONENT_LIB} PRIVATE "DEVUI_BUILD_EPOCH=${devui_build_epoch}LL")
# The SDK's code for size (F2 DP45 (c), decision of 16/10, afternoon): -Os whatever the project's level (the IDF's
# default is -Og, the debug one), after it on the command line, so it wins. The same C and the same behaviour; only
# the code generation differs. A project at -O2 for speed keeps it in its own code, and -O0 (no optimization, to
# debug the SDK) is kept too. Measured on the LED example: examples/led/README.md, "Tamanho".
if(NOT CONFIG_COMPILER_OPTIMIZATION_NONE)
    target_compile_options(${COMPONENT_LIB} PRIVATE -Os)
endif()
# the core's reassembly of a message in more than one frame in the port's allocator, by capabilities (devui_rx.h,
# devui_esp.c: devui_port_realloc), never a plain malloc that may hand out PSRAM (scope §17)
target_compile_definitions(${COMPONENT_LIB} PRIVATE DEVUI_PORT_ALLOC)
# The vault mode (F3 T8.2, P79; CONFIG_DEVUI_VAULT, off by default): the core's code and its RAM in devui_conn_t only
# with it, and the X25519 of the Everest/HACL* inside the IDF's mbedTLS (3rdparty/everest), compiled by
# devui_esp_x25519.c with the variant on (the IDF builds the library without it); its warnings are the library's.
if(CONFIG_DEVUI_VAULT)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE DEVUI_VAULT=1)
    set(devui_everest "${IDF_PATH}/components/mbedtls/mbedtls/3rdparty/everest")
    set_source_files_properties(devui_esp_x25519.c PROPERTIES
        INCLUDE_DIRECTORIES "${devui_everest}/library;${devui_everest}/include/everest;${devui_everest}/include/everest/kremlib;${devui_everest}/include;${IDF_PATH}/components/mbedtls/mbedtls/library"
        COMPILE_OPTIONS "-w")
else()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE DEVUI_VAULT=0)
endif()
if(CONFIG_DEVUI_TEST_TLS_RECORDS)
    # esp-tls turns its own debug log on after the SDK's hook and would replace the SDK's callback (T7.6)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=mbedtls_esp_enable_debug_log")
endif()
# The trust profile (F1 T2.10, T2.11): the roots and the order keys of the release, dev or test/self-host build,
# checked here (a refused release does not configure) and again in the app image after the link (cmake/DevuiTrust.cmake)
include("${sdk}/cmake/DevuiTrust.cmake")
devui_trust(${COMPONENT_LIB} "${sdk}" "${CMAKE_CURRENT_LIST_DIR}")
include("${sdk}/cmake/DevuiBundle.cmake")
include("${sdk}/cmake/DevuiSchema.cmake")
