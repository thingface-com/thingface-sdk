# devui_improv (25/11/2026; D-C18 of the hub's proposal 2026-11-25-dispositivos-da-comunidade): Improv Serial on the
# console's serial, an optional component beside devui. The Wi-Fi it is given and the redirect URL of the pairing code;
# the core (improv_core.c) and the parsing (improv_proto.c, no ESP-IDF header: tests/test_improv.c on the PC) came from
# the LED example, which uses this component now (its Improv over BLE stays in the example, on the same core).
idf_component_register(
    SRCS "improv_serial.c" "improv_core.c" "improv_proto.c"
    INCLUDE_DIRS "include"
    REQUIRES devui esp_wifi esp_event freertos
    PRIV_REQUIRES esp_app_format esp_driver_uart esp_driver_usb_serial_jtag log mbedtls)
# the SDK's code for size, as devui (-Os whatever the project's level)
if(NOT CONFIG_COMPILER_OPTIMIZATION_NONE)
    target_compile_options(${COMPONENT_LIB} PRIVATE -Os)
endif()
