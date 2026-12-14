# devui_ota (P87, T39.1 to T39.5): the remote firmware update, an optional component beside devui. The core's engine
# and envelope (core/src/devui_ota_engine.c, devui_fw.c), the ESP-IDF's platform (devui_ota_esp.c) and the Ed25519 of
# the HAL (devui_ota_ed25519.c on Monocypher 4.0.2, monocypher/: BSD-2-Clause or CC0-1.0, in NOTICE). An app without it
# builds and runs as before. In the repository the core is three levels up; in the package for the ESP Component
# Registry (tools/pack_component.py) it sits beside this file.
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/core/src")
    set(sdk "${CMAKE_CURRENT_LIST_DIR}")
else()
    set(sdk "${CMAKE_CURRENT_LIST_DIR}/../../..")
endif()
set(core "${sdk}/core")

set(embed "")
set(gen "${CMAKE_CURRENT_BINARY_DIR}/devui_ota_gen")
# the checks and the header only when the build is configured, not in the IDF's early expansion of the
# requirements (a script run without the project's sdkconfig)
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    # The download checks the storage's chain (Cloudflare R2): its roots are P-384 keys (GTS Root R4 signs the
    # ECDSA intermediate WE1 with ECDSA P-384/SHA-384; 14/11/2026, docs/ota.md "O pacote de CAs"). The SDK's mbedTLS
    # cut of the examples turns P-384 off; with it off the chain does not verify and no board would ever update, so
    # an app that links devui_ota does not build (below: the check waits for the whole project, since every component
    # found is built, and the repository's examples find this one beside devui whether they use it or not).
    set(unfit "")
    if(NOT CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED)
        set(unfit "o download do firmware precisa da curva P-384 (as raízes do armazenamento são P-384): ligue "
                  "CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED (docs/ota.md, \"O pacote de CAs\")")
    endif()
    if(CONFIG_DEVUI_OTA_CA_MINIMAL)
        set(embed "ca/minimal.pem")
    elseif(NOT CONFIG_MBEDTLS_CERTIFICATE_BUNDLE)
        set(unfit "o download usa o pacote de CAs do ESP-IDF: ligue CONFIG_MBEDTLS_CERTIFICATE_BUNDLE (ou "
                  "CONFIG_DEVUI_OTA_CA_MINIMAL, com o risco que a ajuda dele descreve)")
    endif()
    string(REPLACE ";" "" unfit "${unfit}")

    # The firmware keys of the configuration (CONFIG_DEVUI_OTA_KEY_1..4, the portal's 64 hex characters), checked
    # here and turned into bytes in a header of the build: a typo fails the configure, never a board in the field.
    set(keys_c "")
    set(n_keys 0)
    set(seen "")
    set(gap "")
    foreach(i 1 2 3 4)
        set(v "${CONFIG_DEVUI_OTA_KEY_${i}}")
        string(STRIP "${v}" v)
        if("${v}" STREQUAL "")
            if(gap STREQUAL "")
                set(gap ${i})
            endif()
            continue()
        endif()
        if(NOT gap STREQUAL "")
            message(FATAL_ERROR "devui_ota: CONFIG_DEVUI_OTA_KEY_${i} sem a CONFIG_DEVUI_OTA_KEY_${gap}: o anel "
                    "não tem buraco")
        endif()
        string(TOLOWER "${v}" v)
        string(LENGTH "${v}" len)
        if(NOT len EQUAL 64 OR NOT v MATCHES "^[0-9a-f]+$")
            message(FATAL_ERROR "devui_ota: CONFIG_DEVUI_OTA_KEY_${i} não é uma chave pública: são 64 caracteres "
                    "hex (a \"Chave pública (hex)\" do portal), e veio \"${v}\" (${len} caracteres)")
        endif()
        if(v MATCHES "^0+$")
            message(FATAL_ERROR "devui_ota: CONFIG_DEVUI_OTA_KEY_${i} é só zeros")
        endif()
        if(v IN_LIST seen)
            message(FATAL_ERROR "devui_ota: CONFIG_DEVUI_OTA_KEY_${i} repete uma chave anterior do anel")
        endif()
        list(APPEND seen "${v}")
        string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1, " bytes "${v}")
        string(APPEND keys_c "    {${bytes}},\n")
        math(EXPR n_keys "${n_keys} + 1")
    endforeach()
    set(rows ${n_keys})
    if(n_keys EQUAL 0)
        set(keys_c "    {0},\n")
        set(rows 1)
    endif()
    string(CONCAT text "/* Generated from CONFIG_DEVUI_OTA_KEY_1..4 by ports/esp-idf/devui_ota/CMakeLists.txt. */\n"
           "#include <stdint.h>\n"
           "#define DEVUI_OTA_CFG_N_KEYS ${n_keys}u\n"
           "static const uint8_t devui_ota_cfg_keys[${rows}][32] = {\n${keys_c}};\n")
    set(old "")
    if(EXISTS "${gen}/devui_ota_cfg_keys.h")
        file(READ "${gen}/devui_ota_cfg_keys.h" old)
    endif()
    if(NOT old STREQUAL text)
        file(WRITE "${gen}/devui_ota_cfg_keys.h" "${text}")
    endif()
endif()

idf_component_register(
    SRCS "${core}/src/devui_fw.c" "${core}/src/devui_ota_engine.c" "devui_ota_esp.c" "devui_ota_ed25519.c"
         "monocypher/monocypher.c" "monocypher/monocypher-ed25519.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "monocypher" "${gen}"
    EMBED_TXTFILES ${embed}
    REQUIRES devui
    PRIV_REQUIRES app_update esp_partition esp_http_client esp_timer esp_system nvs_flash mbedtls freertos log
                  esp_app_format)
# the SDK's code for size, as devui (-Os whatever the project's level)
if(NOT CONFIG_COMPILER_OPTIMIZATION_NONE)
    target_compile_options(${COMPONENT_LIB} PRIVATE -Os)
endif()
# The mbedTLS that cannot download (unfit, above): fails the configure when a component of the project links devui_ota,
# checked once the whole project is registered.
function(_devui_ota_unfit ota_lib why)
    idf_build_get_property(components BUILD_COMPONENTS)
    foreach(c ${components})
        idf_component_get_property(lib "${c}" COMPONENT_LIB)
        if("${lib}" STREQUAL "" OR NOT TARGET "${lib}" OR "${lib}" STREQUAL "${ota_lib}")
            continue()
        endif()
        get_target_property(type "${lib}" TYPE)
        set(links "")
        if(NOT type STREQUAL "INTERFACE_LIBRARY")
            get_target_property(links "${lib}" LINK_LIBRARIES)
        endif()
        get_target_property(ilinks "${lib}" INTERFACE_LINK_LIBRARIES)
        if("${ota_lib}" IN_LIST links OR "${ota_lib}" IN_LIST ilinks)
            message(FATAL_ERROR "devui_ota (pedido por ${c}): ${why}")
        endif()
    endforeach()
endfunction()
if(NOT CMAKE_BUILD_EARLY_EXPANSION AND NOT unfit STREQUAL "")
    # EVAL bakes the values in now: a deferred call reads its variables only when it runs, in another scope
    cmake_language(EVAL CODE
        "cmake_language(DEFER DIRECTORY [[${CMAKE_SOURCE_DIR}]] CALL _devui_ota_unfit [[${COMPONENT_LIB}]] [[${unfit}]])")
endif()
# the library's warnings are its own
set_source_files_properties("monocypher/monocypher.c" "monocypher/monocypher-ed25519.c" PROPERTIES COMPILE_OPTIONS "-w")
