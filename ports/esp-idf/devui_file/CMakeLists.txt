# devui_file (spec §13n; proposal 2026-12-06-arquivos-do-dispositivo): the board sends a file of up to 100 MiB to the
# cloud, in parts, by HTTPS straight to the storage, and resumes after a drop or a restart. An optional component
# beside devui, as devui_ota: an app without it builds and runs as before. It uses only devui's public API
# (devui_db_request) and the ESP-IDF's esp_http_client; the parsing of the cloud's answers (devui_file_parse.c, no
# ESP-IDF header) runs on the PC too (tests/test_file_parse.c).
set(unfit "")
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    # The storage's chain (Cloudflare R2) is the OTA download's: roots with P-384 keys, checked by the IDF's bundle
    # of CAs (docs/ota.md, "O pacote de CAs"). Without either, no part would ever be taken: the app does not build.
    if(NOT CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED)
        set(unfit "o envio de arquivos precisa da curva P-384 (as raízes do armazenamento são P-384): ligue "
                  "CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED (docs/arquivos.md)")
    elseif(NOT CONFIG_MBEDTLS_CERTIFICATE_BUNDLE)
        set(unfit "o envio de arquivos usa o pacote de CAs do ESP-IDF: ligue CONFIG_MBEDTLS_CERTIFICATE_BUNDLE "
                  "(docs/arquivos.md)")
    endif()
    string(REPLACE ";" "" unfit "${unfit}")
endif()

idf_component_register(
    SRCS "devui_file.c" "devui_file_parse.c"
    INCLUDE_DIRS "include"
    REQUIRES devui
    PRIV_REQUIRES esp_http_client esp-tls mbedtls freertos log)
# the SDK's code for size, as devui (-Os whatever the project's level)
if(NOT CONFIG_COMPILER_OPTIMIZATION_NONE)
    target_compile_options(${COMPONENT_LIB} PRIVATE -Os)
endif()
# The mbedTLS that cannot reach the storage (unfit, above): fails the configure when a component of the project links
# devui_file, checked once the whole project is registered (the repository's examples find this component beside
# devui whether they use it or not).
function(_devui_file_unfit file_lib why)
    idf_build_get_property(components BUILD_COMPONENTS)
    foreach(c ${components})
        idf_component_get_property(lib "${c}" COMPONENT_LIB)
        if("${lib}" STREQUAL "" OR NOT TARGET "${lib}" OR "${lib}" STREQUAL "${file_lib}")
            continue()
        endif()
        get_target_property(type "${lib}" TYPE)
        set(links "")
        if(NOT type STREQUAL "INTERFACE_LIBRARY")
            get_target_property(links "${lib}" LINK_LIBRARIES)
        endif()
        get_target_property(ilinks "${lib}" INTERFACE_LINK_LIBRARIES)
        if("${file_lib}" IN_LIST links OR "${file_lib}" IN_LIST ilinks)
            message(FATAL_ERROR "devui_file (pedido por ${c}): ${why}")
        endif()
    endforeach()
endfunction()
if(NOT CMAKE_BUILD_EARLY_EXPANSION AND NOT unfit STREQUAL "")
    # EVAL bakes the values in now: a deferred call reads its variables only when it runs, in another scope
    cmake_language(EVAL CODE
        "cmake_language(DEFER DIRECTORY [[${CMAKE_SOURCE_DIR}]] CALL _devui_file_unfit [[${COMPONENT_LIB}]] [[${unfit}]])")
endif()
