# devui_wifi (proposal 2026-12-17-wifi-pelo-celular of the hub): the board's Wi-Fi set up from a phone. An optional
# component beside devui: the board's own network (WPA2), its page (page/index.html, in gzip in wifi_setup_page.c,
# tools/wifi_page.py), the DNS that sends every name to the board, the scan and the test of the network chosen. The
# pure part (wifi_setup_core.c) has no ESP-IDF header: tests/test_wifi_setup.c on the PC. An app that never calls
# devui_wifi_setup_start links none of it (the proposal's §3.8, measured in docs/wifi-pelo-celular.md).
idf_component_register(
    SRCS "devui_wifi.c" "wifi_setup_core.c" "wifi_setup_page.c"
    INCLUDE_DIRS "include"
    REQUIRES devui esp_wifi esp_event
    PRIV_REQUIRES esp_netif esp_http_server esp_timer lwip mbedtls nvs_flash freertos log)
# the SDK's code for size, as devui (-Os whatever the project's level)
if(NOT CONFIG_COMPILER_OPTIMIZATION_NONE)
    target_compile_options(${COMPONENT_LIB} PRIVATE -Os)
endif()
