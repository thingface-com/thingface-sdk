add_executable(test_version test_version.c)
target_link_libraries(test_version PRIVATE devui_core)
target_compile_options(test_version PRIVATE ${DEVUI_WARNINGS})
add_test(NAME version COMMAND test_version)

add_executable(test_conn test_conn.c sha256.c)
target_link_libraries(test_conn PRIVATE devui_core)
target_compile_options(test_conn PRIVATE ${DEVUI_WARNINGS})
add_test(NAME conn COMMAND test_conn)

# The simple database on the device (P82, spec §13k; T17.3): devui_conn_db, the queue of inserts with no cloud and its
# op_id, against a fake cloud that keeps each insert once per op_id.
add_executable(test_db test_db.c sha256.c)
target_link_libraries(test_db PRIVATE devui_core)
target_compile_options(test_db PRIVATE ${DEVUI_WARNINGS})
add_test(NAME db COMMAND test_db)
# the requests through the cloud (spec §13o)
add_executable(test_fetch test_fetch.c sha256.c)
target_link_libraries(test_fetch PRIVATE devui_core)
target_compile_options(test_fetch PRIVATE ${DEVUI_WARNINGS})
add_test(NAME fetch COMMAND test_fetch)
# and with the core of the "8266" profile (a send queue of 1 KB: the queue's limits at the load)
add_executable(test_db_8266 test_db.c sha256.c)
target_link_libraries(test_db_8266 PRIVATE devui_core_8266)
target_compile_options(test_db_8266 PRIVATE ${DEVUI_WARNINGS})
add_test(NAME db_8266 COMMAND test_db_8266)
# The phone's resources (recursos-1.md, P96), with the two cores
add_executable(test_phone test_phone.c sha256.c)
target_link_libraries(test_phone PRIVATE devui_core)
target_compile_options(test_phone PRIVATE ${DEVUI_WARNINGS})
add_test(NAME phone COMMAND test_phone)
add_executable(test_phone_8266 test_phone.c sha256.c)
target_link_libraries(test_phone_8266 PRIVATE devui_core_8266)
target_compile_options(test_phone_8266 PRIVATE ${DEVUI_WARNINGS})
add_test(NAME phone_8266 COMMAND test_phone_8266)

# The core built as on the ESP8266 (F2, decision of 18/10): the "8266" profile and its constants in the flash
# (core/include/devui/devui_config.h), with tests/pgm/pgmspace.h in place of the ESP8266 core's; test_pgm.c keeps the
# app's bundle and manifest in memory no byte read reaches, as the ESP8266's flash.
file(GLOB devui_core_sources ${PROJECT_SOURCE_DIR}/core/src/*.c)
add_library(devui_core_8266 STATIC ${devui_core_sources})
target_compile_definitions(devui_core_8266 PUBLIC DEVUI_PROFILE_8266=1 DEVUI_PGM=1)
target_include_directories(devui_core_8266 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/pgm ${PROJECT_SOURCE_DIR}/core/include)
target_compile_options(devui_core_8266 PRIVATE ${DEVUI_WARNINGS})
add_executable(test_pgm test_pgm.c sha256.c)
target_link_libraries(test_pgm PRIVATE devui_core_8266)
target_compile_options(test_pgm PRIVATE ${DEVUI_WARNINGS})
add_test(NAME pgm COMMAND test_pgm)

# The local mode's core (F3 T9.1, T9.2; spec §13g, P77): the password, the login and its lock, the decision of each
# request, the DVU1 files, the local sessions (0x8000-0xFFFE) and the relay's part of devui-web.1 on the board.
add_executable(test_local test_local.c sha256.c)
target_link_libraries(test_local PRIVATE devui_core)
target_compile_options(test_local PRIVATE ${DEVUI_WARNINGS})
if(MSVC)
    target_compile_definitions(test_local PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
add_test(NAME local COMMAND test_local)

add_executable(test_backoff test_backoff.c)
target_link_libraries(test_backoff PRIVATE devui_core)
target_compile_options(test_backoff PRIVATE ${DEVUI_WARNINGS})
add_test(NAME backoff COMMAND test_backoff)

# The LED example's Wi-Fi decisions: the network Improv stored survives an empty menuconfig, and the wait to join again
# grows (examples/led/main/wifi_policy.c, with no ESP-IDF header).
add_executable(test_wifi_policy test_wifi_policy.c ${PROJECT_SOURCE_DIR}/examples/led/main/wifi_policy.c)
target_include_directories(test_wifi_policy PRIVATE ${PROJECT_SOURCE_DIR}/examples/led/main)
target_compile_options(test_wifi_policy PRIVATE ${DEVUI_WARNINGS})
add_test(NAME wifi_policy COMMAND test_wifi_policy)
# Improv's parsing and decisions (ports/esp-idf/devui_improv/improv_proto.c, no ESP-IDF header; the LED example's until 25/11/2026): the Wi-Fi
# data of both transports, the BLE's RPC packet, when the pairing code is given and when the BLE takes a Wi-Fi.
add_executable(test_improv test_improv.c ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui_improv/improv_proto.c)
target_include_directories(test_improv PRIVATE ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui_improv/include)
target_compile_options(test_improv PRIVATE ${DEVUI_WARNINGS})
add_test(NAME improv COMMAND test_improv)
# devui_wifi's pure part (ports/esp-idf/devui_wifi/wifi_setup_core.c, no ESP-IDF header; proposal
# 2026-12-17-wifi-pelo-celular of the hub): the board's network, the DNS answer, the routes, the JSON, the form, the
# reasons and the times, with the malformed inputs of anyone on the board's network.
add_executable(test_wifi_setup test_wifi_setup.c ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui_wifi/wifi_setup_core.c)
target_include_directories(test_wifi_setup PRIVATE ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui_wifi)
target_compile_options(test_wifi_setup PRIVATE ${DEVUI_WARNINGS})
add_test(NAME wifi_setup COMMAND test_wifi_setup)
# devui_qr (proposal 2026-12-17-wifi-pelo-celular of the hub, section 3.9): the QR code of a text, with Project Nayuki's
# encoder (qrcodegen/, MIT), compiled with its own warnings (the third party's code, not the SDK's).
add_executable(test_qr test_qr.c ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui_qr/devui_qr.c)
target_include_directories(test_qr PRIVATE ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui_qr/include
                           ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui_qr)
target_compile_options(test_qr PRIVATE ${DEVUI_WARNINGS})
add_test(NAME qr COMMAND test_qr)
# devui_qr beside another copy of the same encoder under its own names, as LVGL's lv_qrcode carries it (18/12/2026):
# the build links both (the SDK's copy is devui_qrcodegen_*), and the run compares their codes
add_executable(test_qr_names test_qr_names.c ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui_qr/devui_qr.c
               ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui_qr/qrcodegen/qrcodegen.c)
target_include_directories(test_qr_names PRIVATE ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui_qr/include
                           ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui_qr)
set_source_files_properties(test_qr_names.c ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui_qr/devui_qr.c PROPERTIES
                            COMPILE_OPTIONS "${DEVUI_WARNINGS}")
add_test(NAME qr_names COMMAND test_qr_names)
# devui_file's pure part (ports/esp-idf/devui_file/devui_file_parse.c, no ESP-IDF header): the parts of an upload and
# the cloud's answers of spec §13n.1.
add_executable(test_file_parse test_file_parse.c ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui_file/devui_file_parse.c)
target_include_directories(test_file_parse PRIVATE ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui_file)
target_compile_options(test_file_parse PRIVATE ${DEVUI_WARNINGS})
add_test(NAME file_parse COMMAND test_file_parse)
# devui_file_send itself (ports/esp-idf/devui_file/devui_file.c, the real file) against a cloud and a storage of the
# test, with stubs of the ESP-IDF's headers (tests/file_stub): the resume, a part that stops half way, the hash, the
# refusals and the patience.
add_executable(test_file_send test_file_send.c sha256.c
               ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui_file/devui_file.c
               ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui_file/devui_file_parse.c)
target_include_directories(test_file_send PRIVATE file_stub api/stub ${CMAKE_CURRENT_SOURCE_DIR}
                           ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui_file
                           ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui_file/include
                           ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui/include ${PROJECT_SOURCE_DIR}/core/include)
# a small buffer, so a part of the test (1,000 B) goes in several writes and a PUT can stop after some of it was hashed
target_compile_definitions(test_file_send PRIVATE CONFIG_DEVUI_FILE_BUF=256)
add_test(NAME file_send COMMAND test_file_send)
# The "Estado da placa" example's brightness message (examples/estado-da-placa/main/parse.c, no ESP-IDF header).
add_executable(test_estado_parse test_estado_parse.c ${PROJECT_SOURCE_DIR}/examples/estado-da-placa/main/parse.c)
target_include_directories(test_estado_parse PRIVATE ${PROJECT_SOURCE_DIR}/examples/estado-da-placa/main)
target_compile_options(test_estado_parse PRIVATE ${DEVUI_WARNINGS})
add_test(NAME estado_parse COMMAND test_estado_parse)
# The JSON fields and the form of the F2 examples (F2 T12.1: examples/comum/json_campos.c and
# examples/formulario/main/form.c, both copied into the Arduino examples), with no ESP-IDF header.
add_executable(test_json_campos test_json_campos.c ${PROJECT_SOURCE_DIR}/examples/comum/json_campos.c)
target_include_directories(test_json_campos PRIVATE ${PROJECT_SOURCE_DIR}/examples/comum)
target_compile_options(test_json_campos PRIVATE ${DEVUI_WARNINGS})
add_test(NAME json_campos COMMAND test_json_campos)
add_executable(test_form test_form.c ${PROJECT_SOURCE_DIR}/examples/formulario/main/form.c
               ${PROJECT_SOURCE_DIR}/examples/comum/json_campos.c)
target_include_directories(test_form PRIVATE ${PROJECT_SOURCE_DIR}/examples/formulario/main
                           ${PROJECT_SOURCE_DIR}/examples/comum)
target_compile_options(test_form PRIVATE ${DEVUI_WARNINGS})
if(MSVC)
    target_compile_definitions(test_json_campos PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_definitions(test_form PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
add_test(NAME form COMMAND test_form)
# The samples and the state of the "Painel ao vivo" (examples/painel/main/amostras.c, copied into the Arduino example).
add_executable(test_amostras test_amostras.c ${PROJECT_SOURCE_DIR}/examples/painel/main/amostras.c
               ${PROJECT_SOURCE_DIR}/examples/comum/json_campos.c)
target_include_directories(test_amostras PRIVATE ${PROJECT_SOURCE_DIR}/examples/painel/main
                           ${PROJECT_SOURCE_DIR}/examples/comum)
target_compile_options(test_amostras PRIVATE ${DEVUI_WARNINGS})
if(MSVC)
    target_compile_definitions(test_amostras PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
add_test(NAME amostras COMMAND test_amostras)

# Why a connection ended, as the ESP-IDF port tells it in DEVUI_EV_OFFLINE (F1 T3.4): the rule of
# ports/esp-idf/devui/devui_why.h, with devui.h and the stubs of the ESP-IDF's headers.
add_executable(test_why test_why.c)
target_include_directories(test_why PRIVATE ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui
                           ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui/include ${PROJECT_SOURCE_DIR}/core/include api/stub)
target_compile_options(test_why PRIVATE ${DEVUI_WARNINGS})
add_test(NAME why COMMAND test_why)

# The deadlines of the app's calls in the ESP-IDF port against the worst case of each call in the SDK's task, and the
# numbers devui.h gives (ports/esp-idf/devui/devui_waits.h; item 27 of the F1's decisions of 15/10); the opening's wait,
# the same in the three ports and under the gateway's (27/10).
add_executable(test_waits test_waits.c)
target_include_directories(test_waits PRIVATE ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui)
target_compile_options(test_waits PRIVATE ${DEVUI_WARNINGS})
if(MSVC)
    target_compile_definitions(test_waits PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
add_test(NAME waits COMMAND test_waits ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui/include/devui.h ${PROJECT_SOURCE_DIR})
# The control of devui_stop's cap (11/11): without it (DEVUI_TEST_STOP_NO_CAP), a closer stuck in the client's destroy
# holds STOPPED for ever, and the same test must fail.
add_executable(test_waits_no_cap test_waits.c)
target_include_directories(test_waits_no_cap PRIVATE ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui)
target_compile_options(test_waits_no_cap PRIVATE ${DEVUI_WARNINGS})
target_compile_definitions(test_waits_no_cap PRIVATE DEVUI_TEST_STOP_NO_CAP)
if(MSVC)
    target_compile_definitions(test_waits_no_cap PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
add_test(NAME waits_stop_no_cap COMMAND test_waits_no_cap ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui/include/devui.h
         ${PROJECT_SOURCE_DIR})
set_tests_properties(waits_stop_no_cap PROPERTIES WILL_FAIL TRUE)

# The receiver with an allocator that fails on demand: it includes devui_rx.c itself, so it links the protocol
# codec only, not devui_core.
# (no devui_fw.c: the receiver links with the core alone, as an app with no OTA component; the FW_ATTACH reader is
# in devui_rx.c since the 1.8.1)
add_executable(test_rx_oom test_rx_oom.c ${PROJECT_SOURCE_DIR}/core/src/devui_proto.c)
target_include_directories(test_rx_oom PRIVATE ${PROJECT_SOURCE_DIR}/core/include)
target_compile_options(test_rx_oom PRIVATE ${DEVUI_WARNINGS})
add_test(NAME rx_oom COMMAND test_rx_oom)

# The reassembly in the port's allocator: the receiver built with DEVUI_PORT_ALLOC, as the ESP-IDF component builds
# the core, against a spy allocator (item 27 of the F1's decisions of 15/10).
add_executable(test_rx_alloc test_rx_alloc.c ${PROJECT_SOURCE_DIR}/core/src/devui_rx.c
               ${PROJECT_SOURCE_DIR}/core/src/devui_proto.c)
target_include_directories(test_rx_alloc PRIVATE ${PROJECT_SOURCE_DIR}/core/include)
target_compile_definitions(test_rx_alloc PRIVATE DEVUI_PORT_ALLOC)
target_compile_options(test_rx_alloc PRIVATE ${DEVUI_WARNINGS})
add_test(NAME rx_alloc COMMAND test_rx_alloc)

# Conformance vectors: a byte-for-byte copy of thingface-hub/docs/protocol/vectors/devui-1.vec (tools/sync-vectors.sh of the hub).
# They cover the direct channel too (spec §13p), which the core has only with DEVUI_DIRECT, as in the computer's library.
file(GLOB devui_core_direct_sources ${PROJECT_SOURCE_DIR}/core/src/*.c)
add_library(devui_core_direct STATIC ${devui_core_direct_sources})
target_compile_definitions(devui_core_direct PUBLIC DEVUI_DIRECT)
target_include_directories(devui_core_direct PUBLIC ${PROJECT_SOURCE_DIR}/core/include)
target_compile_options(devui_core_direct PRIVATE ${DEVUI_WARNINGS})
add_executable(test_vectors test_vectors.c)
target_link_libraries(test_vectors PRIVATE devui_core_direct)
target_compile_options(test_vectors PRIVATE ${DEVUI_WARNINGS})
if(MSVC)
    target_compile_definitions(test_vectors PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
add_test(NAME vectors COMMAND test_vectors ${CMAKE_CURRENT_SOURCE_DIR}/vectors/devui-1.vec)
# The firmware update (P87): the signed envelope's vectors (firmware-1.vec, a byte-for-byte copy of the hub's, by its
# tools/sync-vectors.sh) and the engine of devui_ota through the connection against a fake platform (test_ota.c: the
# three controls of T39.1 to T39.3), both with the Ed25519 of the ESP-IDF port's HAL (Monocypher 4.0.2, the library's
# own warnings off).
set(devui_mono ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui_ota/monocypher)
add_library(devui_test_ed25519 STATIC ${devui_mono}/monocypher.c ${devui_mono}/monocypher-ed25519.c
            ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui_ota/devui_ota_ed25519.c)
target_include_directories(devui_test_ed25519 PUBLIC ${devui_mono} ${PROJECT_SOURCE_DIR}/ports/esp-idf/devui_ota
                           PRIVATE ${PROJECT_SOURCE_DIR}/core/include)
add_executable(test_fw_vec test_fw_vec.c sha256.c)
target_link_libraries(test_fw_vec PRIVATE devui_core devui_test_ed25519)
target_compile_options(test_fw_vec PRIVATE ${DEVUI_WARNINGS})
# the release's attachments (SDK 1.7.0): attachment-1.vec, a copy of the hub's
add_executable(test_ax_vec test_ax_vec.c sha256.c)
target_link_libraries(test_ax_vec PRIVATE devui_core devui_test_ed25519)
target_compile_options(test_ax_vec PRIVATE ${DEVUI_WARNINGS})
add_executable(test_ota test_ota.c sha256.c)
target_link_libraries(test_ota PRIVATE devui_core devui_test_ed25519)
target_compile_options(test_ota PRIVATE ${DEVUI_WARNINGS})
if(MSVC)
    target_compile_definitions(test_fw_vec PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_definitions(test_ota PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_definitions(test_ax_vec PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
add_test(NAME fw_vectors COMMAND test_fw_vec ${CMAKE_CURRENT_SOURCE_DIR}/vectors/firmware-1.vec)
add_test(NAME ax_vectors COMMAND test_ax_vec ${CMAKE_CURRENT_SOURCE_DIR}/vectors/attachment-1.vec)
add_test(NAME ota COMMAND test_ota)
# The binary contract of the screen and the history (contrato-1.md, P95): the messages of contrato-1.vec (a byte-for-byte
# copy of the hub's), the rules of the engine, and hours of a board with a cloud that fails, against a model; and the
# same with the core built as on the ESP8266, whose fields' table is in the flash.
foreach(devui_contract_core devui_core devui_core_8266)
    string(REPLACE devui_core test_contract devui_contract_test ${devui_contract_core})
    add_executable(${devui_contract_test} test_contract.c)
    target_link_libraries(${devui_contract_test} PRIVATE ${devui_contract_core} $<$<BOOL:${UNIX}>:m>)
    target_compile_options(${devui_contract_test} PRIVATE ${DEVUI_WARNINGS})
    if(MSVC)
        target_compile_definitions(${devui_contract_test} PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    string(REPLACE test_ "" devui_contract_name ${devui_contract_test})
    add_test(NAME ${devui_contract_name} COMMAND ${devui_contract_test} ${CMAKE_CURRENT_SOURCE_DIR}/vectors/contrato-1.vec)
endforeach()
# The schema, format 2 of the contract (contrato-2.md): the bytes of esquema-2.vec (a byte-for-byte copy of the hub's), in
# the two builds of the core.
foreach(devui_schema_core devui_core devui_core_8266)
    string(REPLACE devui_core test_schema devui_schema_test ${devui_schema_core})
    add_executable(${devui_schema_test} test_schema.c sha256.c)
    target_link_libraries(${devui_schema_test} PRIVATE ${devui_schema_core} $<$<BOOL:${UNIX}>:m>)
    target_compile_options(${devui_schema_test} PRIVATE ${DEVUI_WARNINGS})
    if(MSVC)
        target_compile_definitions(${devui_schema_test} PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    string(REPLACE test_ "" devui_schema_name ${devui_schema_test})
    add_test(NAME ${devui_schema_name} COMMAND ${devui_schema_test} ${CMAKE_CURRENT_SOURCE_DIR}/vectors/esquema-2.vec)
endforeach()
# The same contract on the device's connection (devui_conn_contract.c), with the generated header of tests/contract; and what
# a device with no contract sends, against the frames of the SDK 1.31.0
foreach(devui_contract_core devui_core devui_core_8266)
    string(REPLACE devui_core test_conn_contract devui_contract_test ${devui_contract_core})
    add_executable(${devui_contract_test} test_conn_contract.c sha256.c)
    target_include_directories(${devui_contract_test} PRIVATE contract)
    target_link_libraries(${devui_contract_test} PRIVATE ${devui_contract_core})
    target_compile_options(${devui_contract_test} PRIVATE ${DEVUI_WARNINGS})
    if(MSVC)
        target_compile_definitions(${devui_contract_test} PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    string(REPLACE test_ "" devui_contract_name ${devui_contract_test})
    add_test(NAME ${devui_contract_name} COMMAND ${devui_contract_test})
endforeach()
# And a schema of format 2 on that connection (devui_conn_thing.c): the requests, the program's functions, the answers and the
# actions to the front, with the program of tests/contract/casa_thing.h, which `devui schema gen` wrote: C11, as it asks for
# (conn_thing); and one with lists, of tests/contract/lampadas_thing.h (conn_lists)
foreach(devui_thing_core devui_core devui_core_8266)
    foreach(devui_thing_base test_conn_thing test_conn_lists)
        string(REPLACE devui_core ${devui_thing_base} devui_thing_test ${devui_thing_core})
        add_executable(${devui_thing_test} ${devui_thing_base}.c sha256.c)
        if(devui_thing_base STREQUAL "test_conn_thing")
            target_sources(${devui_thing_test} PRIVATE contract/more_things.c)
        endif()
        set_target_properties(${devui_thing_test} PROPERTIES C_STANDARD 11)
        target_compile_definitions(${devui_thing_test} PRIVATE DEVUI_CONTRACT_FLASH=DEVUI_RODATA)
        target_include_directories(${devui_thing_test} PRIVATE contract)
        target_link_libraries(${devui_thing_test} PRIVATE ${devui_thing_core} $<$<BOOL:${UNIX}>:m>)
        target_compile_options(${devui_thing_test} PRIVATE ${DEVUI_WARNINGS})
        if(MSVC)
            target_compile_definitions(${devui_thing_test} PRIVATE _CRT_SECURE_NO_WARNINGS)
        endif()
        string(REPLACE test_ "" devui_thing_name ${devui_thing_test})
        add_test(NAME ${devui_thing_name} COMMAND ${devui_thing_test})
    endforeach()
endforeach()
add_executable(test_conn_frames test_conn_frames.c sha256.c)
target_link_libraries(test_conn_frames PRIVATE devui_core)
target_compile_options(test_conn_frames PRIVATE ${DEVUI_WARNINGS})
if(MSVC)
    target_compile_definitions(test_conn_frames PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
add_test(NAME conn_frames COMMAND test_conn_frames ${CMAKE_CURRENT_SOURCE_DIR}/frames-1.31.0.txt)

# The trust orders (F2 T10.3): the vectors of the role order and the tests of what the device keeps of them need P-256,
# by OpenSSL 3 (tests/p256.c), as the POSIX port; without it the vectors of the role order are skipped, and said so.
find_package(OpenSSL 3.0 QUIET)
if(OPENSSL_FOUND)
    target_sources(test_vectors PRIVATE p256.c)
    target_link_libraries(test_vectors PRIVATE OpenSSL::Crypto)
    target_compile_definitions(test_vectors PRIVATE DEVUI_VEC_OPENSSL=1)
    add_executable(test_trust_order test_trust_order.c p256.c)
    target_link_libraries(test_trust_order PRIVATE devui_core OpenSSL::Crypto)
    target_compile_options(test_trust_order PRIVATE ${DEVUI_WARNINGS})
    add_test(NAME trust_order COMMAND test_trust_order)
    # the check of orders signed outside the SDK, in the ceremony's tokens (F2 T10.2): tools/order_check_ensaio.sh
    add_executable(order_check order_check.c p256.c)
    target_link_libraries(order_check PRIVATE devui_core OpenSSL::Crypto)
    target_compile_options(order_check PRIVATE ${DEVUI_WARNINGS})
    # The vault mode (F3 T8.2, P79, spec §13i): vault-1.vec (a byte-for-byte copy of the server's) as the responder,
    # and the whole connection with the vectors' keys; x25519 and aead by the POSIX port's OpenSSL file
    set(devui_vault_crypto ${PROJECT_SOURCE_DIR}/ports/posix/devui_posix_vault.c)
    add_executable(test_vault_vec test_vault_vec.c p256.c ${devui_vault_crypto})
    target_include_directories(test_vault_vec PRIVATE ${PROJECT_SOURCE_DIR}/ports/posix/include)
    target_link_libraries(test_vault_vec PRIVATE devui_core OpenSSL::Crypto)
    target_compile_options(test_vault_vec PRIVATE ${DEVUI_WARNINGS})
    add_test(NAME vault_vectors COMMAND test_vault_vec ${CMAKE_CURRENT_SOURCE_DIR}/vectors/vault-1.vec)
    # and a schema of format 2 in that mode (contrato-2.md), with the program of tests/contract/casa_thing.h
    add_executable(test_vault test_vault.c p256.c ${devui_vault_crypto})
    set_target_properties(test_vault PROPERTIES C_STANDARD 11)
    target_include_directories(test_vault PRIVATE ${PROJECT_SOURCE_DIR}/ports/posix/include contract)
    target_link_libraries(test_vault PRIVATE devui_core OpenSSL::Crypto $<$<BOOL:${UNIX}>:m>)
    target_compile_options(test_vault PRIVATE ${DEVUI_WARNINGS})
    add_test(NAME vault COMMAND test_vault ${CMAKE_CURRENT_SOURCE_DIR}/vectors/vault-1.vec)
    # the handshake's cost on the device's side (the responder), on the host with OpenSSL: a reference only (T8.2)
    add_executable(bench_vault bench_vault.c p256.c ${devui_vault_crypto})
    target_include_directories(bench_vault PRIVATE ${PROJECT_SOURCE_DIR}/ports/posix/include)
    target_link_libraries(bench_vault PRIVATE devui_core OpenSSL::Crypto)
    target_compile_options(bench_vault PRIVATE ${DEVUI_WARNINGS})
endif()

# The packer (T5.1): its own tests, and devui_add_bundle in a real build.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
    add_test(NAME pack COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_pack.py)
    # the publishing CLI (F2 T4.4): pack is the packer's, publish against a fake API of the standard library
    add_test(NAME devui_cli COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_devui_cli.py)
    # `devui contract` and its generator (P95): the vectors, the refusals, and the generated header compiled
    add_test(NAME devui_contract COMMAND ${CMAKE_COMMAND} -E env "CC=${CMAKE_C_COMPILER}"
             ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_devui_contract.py)
    # the schema, `format` 2 of the same command (contrato-2.md): the vectors, the refusals, the page's files and the copies
    add_test(NAME devui_schema COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_devui_schema.py)
    # the board's code of a schema (casa.h and devui_thing.hpp), compiled, and running over a false engine, over the real one,
    # and over it in the ESP8266's port
    add_test(NAME devui_thing COMMAND ${CMAKE_COMMAND} -E env "CC=${CMAKE_C_COMPILER}"
             ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_devui_thing.py)
    # the RAM and the flash of the ESP8266 that the header announces: skipped (77), saying how to run it, without its compiler
    add_test(NAME devui_thing_esp8266 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_devui_thing.py --esp8266)
    set_tests_properties(devui_thing_esp8266 PROPERTIES SKIP_RETURN_CODE 77)
    # the step that generates that code in each build: the PlatformIO's, and devui_add_schema in a real one
    add_test(NAME devui_build COMMAND ${CMAKE_COMMAND} -E env "CC=${CMAKE_C_COMPILER}" "CMAKE=${CMAKE_COMMAND}"
             ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_devui_build.py)
    # the same schema in Rust (bindings/rust): the generator, which asks for nothing; the module and the generated code over the
    # real engine, their tables against the ones of casa.h; and the generator of the sys.rs, with the marks of the headers they
    # came from. The two of cargo are skipped (77), saying why, on a machine without it or without the crates they ask for
    add_test(NAME rust_schema COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/bindings/rust/thing-tests/test_generator.py)
    foreach(devui_rust thing gen)
        add_test(NAME rust_${devui_rust} COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_rust.py
                 ${CMAKE_CURRENT_BINARY_DIR}/cargo ${devui_rust})
        set_tests_properties(rust_${devui_rust} PROPERTIES SKIP_RETURN_CODE 77 RESOURCE_LOCK devui_cargo)
    endforeach()
    # a program with no contract does not carry its engine, nor one with no schema of format 2 its codec
    if(CMAKE_NM)
        add_test(NAME contract_link COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_contract_link.py
                 ${CMAKE_NM} $<TARGET_FILE:test_conn_contract> $<TARGET_FILE:test_schema> $<TARGET_FILE:test_conn_thing>
                 $<TARGET_FILE:test_conn>
                 $<TARGET_FILE:test_conn_frames>)
    endif()
    # `devui units register`: the board's identity from a fake serial port, and the pre-registration in a fake API
    add_test(NAME devui_units COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_devui_units.py)
    # the named actions of the manifest (F3 B18 etapa 3): acoes.json in the packer, the CLI and devui_add_bundle
    add_test(NAME acoes COMMAND ${CMAKE_COMMAND} -E env "CMAKE=${CMAKE_COMMAND}"
             ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_acoes.py)
    # the packer's room per target against the build (decision of 15/10, DP29 of the F2), and the IDF_TARGET that
    # devui_add_bundle passes it
    add_test(NAME app_room COMMAND ${CMAKE_COMMAND} -E env "CMAKE=${CMAKE_COMMAND}"
             ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_app_room.py)
    # devui_qr read back by OpenCV's decoder (tests/test_qr_decode.py): only where cv2 and numpy import; elsewhere the
    # test is not registered, and this line is what says so (never a pass for nothing)
    execute_process(COMMAND ${Python3_EXECUTABLE} -c "import cv2, numpy" RESULT_VARIABLE devui_no_cv2
                    OUTPUT_QUIET ERROR_QUIET)
    if(devui_no_cv2 EQUAL 0)
        add_test(NAME qr_decode COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_qr_decode.py
                 $<TARGET_FILE:test_qr>)
    else()
        message(STATUS "qr_decode: sem o OpenCV (cv2) e o numpy no Python, o teste não é registrado")
    endif()
    # visual/thingface-ui, served by the cloud by version (docs/aparencia.md): the files are the version's, and a major loses no name
    add_test(NAME visual_versions COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_visual.py)
    # devui_wifi's page (tools/wifi_page.py): the gzip in wifi_setup_page.c is page/index.html as it is, within budget
    add_test(NAME wifi_page COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/wifi_page.py --check)
    # the copy of the lib the board serves in the local mode (F3 T9.2): its gzip is the file of its SHA-256
    add_test(NAME local_lib COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/local_assets.py --self-check)
    # security.txt (RFC 9116) and SECURITY.md (F2 T14.1): valid, a month from Expires, the same as the server's
    add_test(NAME security_txt COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_security_txt.py)
    # the SDK's partition table, room for a 512 KB bundle, named by the examples and by the packer's warning (F2 T3.2)
    add_test(NAME partitions COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_partitions.py)
    # every event the ESP-IDF port queues has its case in handle(), per build (test of 31/10: devui_local's had none)
    add_test(NAME port_events COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_port_events.py)
    # how that port lets go of a connection, its own functions over an ESP-IDF of the test: all the memory comes back, and the
    # SDK's task never waits for a WebSocket task that is stuck
    add_test(NAME port_drop COMMAND ${CMAKE_COMMAND} -E env "CC=${CMAKE_C_COMPILER}"
             ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_port_drop.py)
    set_tests_properties(port_drop PROPERTIES SKIP_RETURN_CODE 77)
    # the SDK as a component of the Registry (F1 T2.14): the package and the check of the build's lock
    add_test(NAME component COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_check_lock.py)
    # the SDK's version (P86): the same number in every place and the changelog by version (tools/check_version.py),
    # and tools/bump_version.py in a temporary git repository, each refusal and check seen failing
    add_test(NAME version_places COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/check_version.py)
    add_test(NAME bump_version COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_bump_version.py)
    # the manifest_hash of the examples' dependencies.lock (T45.5 of the OTA): the IDF Component Manager's own calculation,
    # the stale hash seen failing; skipped (77) without the IDF's python, as in the VM
    add_test(NAME lock_hashes COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_lock_hashes.py)
    set_tests_properties(lock_hashes PROPERTIES SKIP_RETURN_CODE 77)
    # the trust profiles (F1 T2.10, T2.11): release, dev and test/self-host, with roots and order keys made by openssl;
    # the generated header is compiled by this C compiler and its bytes are the image of check-bin
    add_test(NAME trust COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_trust.py ${CMAKE_C_COMPILER})
    # the image of a Rust firmware (tools/check_rust_image.py, decision of 16/10): the IDF's elf2image arguments and the
    # control's tamper; tools/ci_idf_led.sh also runs it on its build, where the image must be the IDF's, byte for byte
    add_test(NAME check_rust_image COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_check_rust_image.py)
    # the license check (F2 T16.1): the SDK passes, and a file of the GNU copyleft planted in a copy of it fails
    add_test(NAME licenses COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_check_licenses.py)
    # the clock floor's start, the build date, refused more than a day after the SDK's newest commit (F1 T2.12)
    add_test(NAME build_epoch COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_build_epoch.py
             ${CMAKE_COMMAND})
    include(${PROJECT_SOURCE_DIR}/cmake/DevuiBundle.cmake)
    add_executable(test_bundle test_bundle.c sha256.c)
    target_compile_options(test_bundle PRIVATE ${DEVUI_WARNINGS})
    if(MSVC)
        target_compile_definitions(test_bundle PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    devui_add_bundle(test_bundle ${CMAKE_CURRENT_SOURCE_DIR}/web --product teste --version 0.0.1)
    add_test(NAME bundle COMMAND test_bundle)
endif()

# The public API of scope §6.3, frozen at the end of the F1 (T2.9), checked by compiling against devui.h with stubs of
# the ESP-IDF's headers; and the hello world of the scope, the very file of examples/hello, against the same header.
# DEVUI_API_HEADER_DIR points elsewhere for the control: the header of 13/10 must fail it.
set(DEVUI_API_HEADER_DIR "${PROJECT_SOURCE_DIR}/ports/esp-idf/devui/include" CACHE PATH "devui.h to check")
add_library(devui_api_check OBJECT api/api_check.c)
target_include_directories(devui_api_check PRIVATE "${DEVUI_API_HEADER_DIR}" ${PROJECT_SOURCE_DIR}/core/include api/stub)
target_compile_options(devui_api_check PRIVATE ${DEVUI_WARNINGS})
add_library(devui_hello_check OBJECT ${PROJECT_SOURCE_DIR}/examples/hello/main/hello.c)
target_include_directories(devui_hello_check PRIVATE "${DEVUI_API_HEADER_DIR}" ${PROJECT_SOURCE_DIR}/core/include api/stub)
# the snippet of the scope as it is: ctx unused, and app_main's statements before a declaration (C99)
if(MSVC)
    target_compile_options(devui_hello_check PRIVATE ${DEVUI_WARNINGS} /wd4100)
else()
    target_compile_options(devui_hello_check PRIVATE ${DEVUI_WARNINGS} -Wno-unused-parameter)
endif()

# The app's callbacks swapped while the SDK's task calls them (devui_cb.h, the race found by F1 T3.1), with real
# threads: POSIX threads and C11 atomics in this test only (the core stays C99). The CI's tsan job runs it under
# ThreadSanitizer; DEVUI_CB_STRESS_MS sets the length of its stress (1000 ms by default).
find_package(Threads)
if(CMAKE_USE_PTHREADS_INIT)
    add_executable(test_cb test_cb.c)
    set_target_properties(test_cb PROPERTIES C_STANDARD 11)
    target_link_libraries(test_cb PRIVATE devui_core Threads::Threads)
    target_compile_options(test_cb PRIVATE ${DEVUI_WARNINGS})
    add_test(NAME cb COMMAND test_cb)
    # a schema of format 2 with the SDK and the program in two threads (devui_conn_thing.c), for ThreadSanitizer too
    # (DEVUI_THING_STRESS_MS, 1000 ms by default)
    add_executable(test_thing_threads test_thing_threads.c sha256.c)
    set_target_properties(test_thing_threads PROPERTIES C_STANDARD 11 C_EXTENSIONS ON)
    target_include_directories(test_thing_threads PRIVATE contract)
    target_link_libraries(test_thing_threads PRIVATE devui_core Threads::Threads $<$<BOOL:${UNIX}>:m>)
    target_compile_options(test_thing_threads PRIVATE ${DEVUI_WARNINGS})
    add_test(NAME thing_threads COMMAND test_thing_threads)
endif()

# The Arduino layer (F2 T11.1): arduino/src/DevUI.cpp on the PC against fakes of the SDK and of the serial, with the
# hello world of scope §6.3 in Arduino, the very file arduino/examples/Hello/Hello.ino, run through it (C++20, for the
# designated initializers of DEVUI_CONFIG_DEFAULT). A method of the hello world renamed in DevUI.h breaks this build:
# the control of T11.1. devui.h goes to devui/devui.h, as in the package (tools/pack_arduino.py): beside DevUI.h, a
# file system that ignores case would take one for the other.
include(CheckLanguage)
check_language(CXX)
if(CMAKE_CXX_COMPILER)
    enable_language(CXX)
    set(arduino_inc "${CMAKE_CURRENT_BINARY_DIR}/arduino_inc")
    configure_file(${PROJECT_SOURCE_DIR}/ports/esp-idf/devui/include/devui.h "${arduino_inc}/devui/devui.h" COPYONLY)
    add_executable(test_arduino arduino/test_arduino.cpp arduino/hello_ino.cpp
                   ${PROJECT_SOURCE_DIR}/arduino/src/DevUI.cpp)
    target_include_directories(test_arduino PRIVATE ${PROJECT_SOURCE_DIR}/arduino/src "${arduino_inc}" arduino/stub
                               api/stub ${PROJECT_SOURCE_DIR}/arduino/examples/Hello)
    set_target_properties(test_arduino PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    if(MSVC)
        set(arduino_warnings /W4 /utf-8)
        if(DEVUI_WERROR)
            list(APPEND arduino_warnings /WX)
        endif()
    else()
        set(arduino_warnings -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
        if(DEVUI_WERROR)
            list(APPEND arduino_warnings -Werror)
        endif()
    endif()
    target_compile_options(test_arduino PRIVATE ${arduino_warnings})
    # the app's callbacks go through the core's devui_cb.c, as on the board; the test swaps them from real threads
    target_link_libraries(test_arduino PRIVATE devui_core)
    if(TARGET Threads::Threads)
        target_link_libraries(test_arduino PRIVATE Threads::Threads)
    endif()
    add_test(NAME arduino COMMAND test_arduino)
    # DevUIOta (T42.2, T43.2): the portal's hex into the ring of devui_ota_begin, against a devui_ota_begin of the test
    configure_file(${PROJECT_SOURCE_DIR}/ports/esp-idf/devui_ota/include/devui_ota.h "${arduino_inc}/devui/devui_ota.h"
                   COPYONLY)
    add_executable(test_arduino_ota arduino/test_arduino_ota.cpp ${PROJECT_SOURCE_DIR}/arduino/src/DevUIOta.cpp)
    target_include_directories(test_arduino_ota PRIVATE ${PROJECT_SOURCE_DIR}/arduino/src "${arduino_inc}" arduino/stub
                               api/stub)
    set_target_properties(test_arduino_ota PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_compile_options(test_arduino_ota PRIVATE ${arduino_warnings})
    target_link_libraries(test_arduino_ota PRIVATE devui_core)
    add_test(NAME arduino_ota COMMAND test_arduino_ota)
    # DEVUI_ARDUINO_SERIAL=0: the shell never opens nor writes the serial (a board whose TX drives a relay); the
    # control is the same file with the serial on, which must fail
    foreach(quiet_serial 0 1)
        if(quiet_serial)
            set(quiet_name test_arduino_quiet_control)
        else()
            set(quiet_name test_arduino_quiet)
        endif()
        add_executable(${quiet_name} arduino/test_arduino_quiet.cpp ${PROJECT_SOURCE_DIR}/arduino/src/DevUI.cpp)
        target_include_directories(${quiet_name} PRIVATE ${PROJECT_SOURCE_DIR}/arduino/src "${arduino_inc}"
                                   arduino/stub api/stub)
        target_compile_definitions(${quiet_name} PRIVATE DEVUI_ARDUINO_SERIAL=${quiet_serial})
        set_target_properties(${quiet_name} PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
        target_compile_options(${quiet_name} PRIVATE ${arduino_warnings})
        target_link_libraries(${quiet_name} PRIVATE devui_core)
        if(TARGET Threads::Threads)
            target_link_libraries(${quiet_name} PRIVATE Threads::Threads)
        endif()
        add_test(NAME ${quiet_name} COMMAND ${quiet_name})
    endforeach()
    set_tests_properties(test_arduino_quiet_control PROPERTIES WILL_FAIL TRUE)
    # The ESP8266 port's pieces that do not touch the chip (F2 review of 18/10): the storage's log in its sector, against
    # a NOR flash of the test with power cuts
    add_executable(test_store8266 arduino/test_store8266.cpp)
    target_include_directories(test_store8266 PRIVATE ${PROJECT_SOURCE_DIR}/arduino/src ${PROJECT_SOURCE_DIR}/core/include)
    target_link_libraries(test_store8266 PRIVATE devui_core) # devui_reset_begin over the log
    set_target_properties(test_store8266 PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_compile_options(test_store8266 PRIVATE ${arduino_warnings})
    add_test(NAME store8266 COMMAND test_store8266)
    # and the firmware update's arithmetic (T43.2, devui_8266_ota.h): the free space by layout (4m3m refused), where the
    # Updater writes, the byte 2 given back to the copy read back, the sketch's size by the core's rule
    add_executable(test_ota8266 arduino/test_ota8266.cpp)
    target_include_directories(test_ota8266 PRIVATE ${PROJECT_SOURCE_DIR}/arduino/src)
    set_target_properties(test_ota8266 PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_compile_options(test_ota8266 PRIVATE ${arduino_warnings})
    add_test(NAME ota8266 COMMAND test_ota8266)
    # and the binary contract's calls (P95, devui_8266_contract.h), over the real engine of both profiles
    foreach(contract_core devui_core devui_core_8266)
        set(contract_name contract8266)
        if(contract_core STREQUAL "devui_core_8266")
            set(contract_name contract8266_pgm)
        endif()
        add_executable(test_${contract_name} arduino/test_contract8266.cpp)
        target_include_directories(test_${contract_name} PRIVATE ${PROJECT_SOURCE_DIR}/arduino/src "${arduino_inc}"
                                   api/stub contract)
        target_link_libraries(test_${contract_name} PRIVATE ${contract_core})
        set_target_properties(test_${contract_name} PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
        target_compile_options(test_${contract_name} PRIVATE ${arduino_warnings})
        add_test(NAME ${contract_name} COMMAND test_${contract_name})
    endforeach()
    # and a schema of format 2's (devui_8266_contract.h, Thing), with a connection of the core and the program of
    # tests/contract/casa_thing.h in C++: one thread, a delay() inside the program's functions included
    foreach(thing_core devui_core devui_core_8266)
        set(thing_name thing8266)
        if(thing_core STREQUAL "devui_core_8266")
            set(thing_name thing8266_pgm)
        endif()
        add_executable(test_${thing_name} arduino/test_thing8266.cpp contract/more_things.c sha256.c)
        set_target_properties(test_${thing_name} PROPERTIES C_STANDARD 11)
        target_include_directories(test_${thing_name} PRIVATE ${PROJECT_SOURCE_DIR}/arduino/src "${arduino_inc}"
                                   api/stub contract ${CMAKE_CURRENT_SOURCE_DIR})
        target_link_libraries(test_${thing_name} PRIVATE ${thing_core} $<$<BOOL:${UNIX}>:m>)
        set_target_properties(test_${thing_name} PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
        target_compile_options(test_${thing_name} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:${arduino_warnings}>)
        if(MSVC)
            target_compile_definitions(test_${thing_name} PRIVATE _CRT_SECURE_NO_WARNINGS)
            target_compile_options(test_${thing_name} PRIVATE /wd4459) # the harness's short names, in C, beside the header's
        endif()
        add_test(NAME ${thing_name} COMMAND test_${thing_name})
    endforeach()
    # and the way in of its WebSocket: a message in fragments joined, the limit, what the server must not send
    add_executable(test_ws8266 arduino/test_ws8266.cpp)
    target_include_directories(test_ws8266 PRIVATE ${PROJECT_SOURCE_DIR}/arduino/src)
    set_target_properties(test_ws8266 PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_compile_options(test_ws8266 PRIVATE ${arduino_warnings})
    add_test(NAME ws8266 COMMAND test_ws8266)
    # and BearSSL's stack of its own (decision 26 of 18/10): the reference count, the paint, the high-water mark
    add_executable(test_stack8266 arduino/test_stack8266.cpp)
    target_include_directories(test_stack8266 PRIVATE ${PROJECT_SOURCE_DIR}/arduino/src)
    set_target_properties(test_stack8266 PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_compile_options(test_stack8266 PRIVATE ${arduino_warnings})
    add_test(NAME stack8266 COMMAND test_stack8266)
    # and the cap of its clock floor when an anchor signed the gateway's leaf (decision 24 of 18/10), with the core's
    # devui_floor_next
    add_executable(test_x509_8266 arduino/test_x509_8266.cpp sha256.c)
    target_include_directories(test_x509_8266 PRIVATE ${PROJECT_SOURCE_DIR}/arduino/src ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(test_x509_8266 PRIVATE devui_core)
    set_target_properties(test_x509_8266 PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_compile_options(test_x509_8266 PRIVATE $<$<COMPILE_LANGUAGE:CXX>:${arduino_warnings}>)
    add_test(NAME x509_8266 COMMAND test_x509_8266)
    # The devui_bundle.h of `devui pack` (F2 T11.2), from tests/web, against devui_add_bundle (the ESP-IDF path) for the
    # same folder, with the packer's defaults on both: the same bytes, and one object for two .cpp that include it.
    if(Python3_FOUND)
        set(arduino_bundle "${CMAKE_CURRENT_BINARY_DIR}/arduino_bundle")
        file(GLOB web_files CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/web/*")
        add_custom_command(
            OUTPUT "${arduino_bundle}/devui_bundle.h"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${arduino_bundle}"
            COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/devui_pack.py" "${CMAKE_CURRENT_SOURCE_DIR}/web"
                    --arduino "${arduino_bundle}/devui_bundle.h"
            DEPENDS ${web_files} "${PROJECT_SOURCE_DIR}/tools/devui_pack.py"
            COMMENT "devui pack tests/web --arduino"
            VERBATIM)
        # with the core's devui_manifest_names: the pair of the header passes the SDK's check at boot, and a hash
        # edited by hand does not
        add_executable(test_arduino_bundle arduino/test_arduino_bundle.cpp arduino/bundle_a.cpp sha256.c
                       "${arduino_bundle}/devui_bundle.h")
        target_link_libraries(test_arduino_bundle PRIVATE devui_core)
        target_include_directories(test_arduino_bundle PRIVATE "${arduino_bundle}" ${PROJECT_SOURCE_DIR}/arduino/src
                                   "${arduino_inc}" arduino/stub api/stub ${CMAKE_CURRENT_SOURCE_DIR})
        set_target_properties(test_arduino_bundle PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON
                              CXX_EXTENSIONS OFF)
        target_compile_options(test_arduino_bundle PRIVATE ${arduino_warnings})
        devui_add_bundle(test_arduino_bundle ${CMAKE_CURRENT_SOURCE_DIR}/web)
        add_test(NAME arduino_bundle COMMAND test_arduino_bundle)
    endif()
    # The examples' sketches (F2 T12.1), compiled against the stubs and never run: a method of DevUI.h one calls
    # renamed, or a sketch that does not compile, breaks this build. The build on the core is tools/arduino_build.py.
    # The C files a sketch shares with its ESP-IDF twin come from there, as the package puts them in the sketch's
    # folder (tools/pack_arduino.py, TWINS).
    set(twin_c_Ola "${PROJECT_SOURCE_DIR}/examples/comum/json_campos.c")
    set(twin_c_Painel "${PROJECT_SOURCE_DIR}/examples/comum/json_campos.c"
        "${PROJECT_SOURCE_DIR}/examples/painel/main/amostras.c")
    set(twin_c_Formulario "${PROJECT_SOURCE_DIR}/examples/comum/json_campos.c"
        "${PROJECT_SOURCE_DIR}/examples/formulario/main/form.c")
    # #include <ThingFace.h> alone (arduino-lint LS008, decision of 16/10): the same shell as DevUI.h
    add_library(arduino_thingface_h OBJECT arduino/thingface_h.cpp)
    target_include_directories(arduino_thingface_h PRIVATE ${PROJECT_SOURCE_DIR}/arduino/src "${arduino_inc}"
                               arduino/stub api/stub ${PROJECT_SOURCE_DIR}/core/include)
    set_target_properties(arduino_thingface_h PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    target_compile_options(arduino_thingface_h PRIVATE ${arduino_warnings})
    foreach(ex Ola Formulario Painel)
        set(ex_dir "${PROJECT_SOURCE_DIR}/arduino/examples/${ex}")
        add_library(arduino_example_${ex} OBJECT arduino/example_ino.cpp ${twin_c_${ex}})
        target_compile_definitions(arduino_example_${ex} PRIVATE "DEVUI_SKETCH=\"${ex}.ino\"")
        target_include_directories(arduino_example_${ex} PRIVATE "${ex_dir}" ${PROJECT_SOURCE_DIR}/arduino/src
                                   "${arduino_inc}" arduino/stub api/stub ${PROJECT_SOURCE_DIR}/examples/comum ${PROJECT_SOURCE_DIR}/core/include
                                   ${PROJECT_SOURCE_DIR}/examples/formulario/main
                                   ${PROJECT_SOURCE_DIR}/examples/painel/main)
        set_target_properties(arduino_example_${ex} PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON
                              CXX_EXTENSIONS OFF)
        target_compile_options(arduino_example_${ex} PRIVATE ${arduino_warnings})
    endforeach()
else()
    message(STATUS "devui: no C++ compiler, so no test of the Arduino layer (tests/arduino)")
endif()
if(Python3_FOUND)
    # the hello worlds against the scope's text (skipped where the hub is not beside the SDK, as in its CI)
    add_test(NAME hello_scope COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/check_hello.py
             --skip-without-scope)
    set_tests_properties(hello_scope PROPERTIES SKIP_RETURN_CODE 77)
    add_test(NAME check_hello COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_check_hello.py)
    # the reading of the heap A/B's serial logs (F2 T11.3, examples/arduino-heap)
    add_test(NAME heap_report COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_heap_report.py)
    # the Arduino layer's methods are devui.h's functions with the C names (decision of 15/10, DP30 of the F2)
    add_test(NAME arduino_api COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_arduino_api.py)
    # the ESP8266 port's calls of BearSSL that compute run on its stack, through a thunk (decision 26 of 18/10)
    add_test(NAME bssl_stack_8266 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_bssl_stack_8266.py)
    # the Arduino library's package (F2 T11.1), with the build date of cmake/DevuiBuildEpoch.cmake
    add_test(NAME arduino_package COMMAND ${CMAKE_COMMAND} -E env "CMAKE=${CMAKE_COMMAND}"
             ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_pack_arduino.py)
    # the PlatformIO project's lock against pio.pinned (F2 T11.4)
    add_test(NAME pio_lock COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_check_pio_lock.py)
    # the ESPUI adapter's package (F2 T16.2): its checks, each seen failing on a copy with its fault
    add_test(NAME espui_package COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_pack_espui.py)
    # the F2 examples (T12.1): the Arduino twins' copies, the test Wi-Fi line, the dev build with the SDK's table,
    # and no access point nor local server in any example (scope §10.2, item 12), with its controls
    add_test(NAME examples COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_examples.py)
    # the documentation (F2 T12.4): the generated pages of docs/ up to date, every public symbol documented, every link
    # and anchor of the site good, with the controls of each
    add_test(NAME docs COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_docs.py)
    # the lock of the frozen v1 API (F1 T14.7, decision of 16/10): devui.h and the Rust binding against the photo in
    # api/ (tools/api_snapshot.py); a removal or a change fails, an addition passes, each seen on a copy
    add_test(NAME api_v1 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_api_snapshot.py)
endif()
# the ESPUI adapter's front bridge (F2 T16.2, adapters/espui/web/js/thingface-ws.js) and ESPUI's controls.js over it,
# as the bundle packed by tools/pack_espui.py holds them, in node with no dependency; with no node or no Python on the
# machine the test is not registered (said here), never passed for nothing
find_program(NODE_EXECUTABLE node)
if(NODE_EXECUTABLE AND Python3_FOUND)
    add_test(NAME espui_bridge
             COMMAND ${NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_espui_bridge.mjs ${Python3_EXECUTABLE})
else()
    message(STATUS "devui: no node or no Python, so no test of the ESPUI adapter's bridge (tests/test_espui_bridge.mjs)")
endif()
# the steps of the Bluetooth proof (tools/placa-ble) against a pretend board, each defect seen failing
if(NODE_EXECUTABLE)
    add_test(NAME placa_ble COMMAND ${NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_placa_ble.mjs)
endif()
