# main/ca.pem holds the roots of the gateway of sdkconfig.local (a test CA, thingface-server-cs/tools/test-ca.sh, or the
# staging's); git ignores it.
# Empty, the firmware trusts the roots of its build: the production roots in the release build (the default), the
# SDK's staging roots in the development one (sdkconfig.dev), the only one that takes a gateway or roots of its own.
if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/ca.pem")
    file(WRITE "${CMAKE_CURRENT_LIST_DIR}/ca.pem" "")
endif()
# Improv Serial is the SDK's devui_improv (25/11/2026); improv.c hands it the test controls' lines, and Improv over BLE
# (improv_ble.c) stays here, on devui_improv's core
idf_component_register(SRCS "main.c" "led.c" "wifi.c" "wifi_policy.c" "controls.c" "improv.c" "improv_ble.c"
                       PRIV_REQUIRES devui devui_improv esp_app_format nvs_flash esp_wifi esp_netif esp_event esp_driver_gpio esp_timer esp_https_ota app_update
                                     esp_driver_uart esp_driver_usb_serial_jtag bt efuse
                       EMBED_TXTFILES "ca.pem")
# -D DEVUI_LED_WEB=<dir> embeds another UI (the bundles of 100 and 500 KB of T5.4)
if(DEFINED DEVUI_LED_WEB)
    set(web "${DEVUI_LED_WEB}")
else()
    set(web "${CMAKE_CURRENT_LIST_DIR}/../web")
endif()
devui_add_bundle(${COMPONENT_LIB} "${web}" --product devui-led --version 0.0.1)
