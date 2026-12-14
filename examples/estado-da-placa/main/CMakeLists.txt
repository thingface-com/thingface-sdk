# main/ca.pem holds the roots of the gateway of sdkconfig.local (test or staging); git ignores it.
# Empty, the firmware trusts the roots of its build: the production roots in the release build (the default), the
# SDK's staging roots in the development one (sdkconfig.dev), the only one that takes a gateway or roots of its own.
if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/ca.pem")
    file(WRITE "${CMAKE_CURRENT_LIST_DIR}/ca.pem" "")
endif()
idf_component_register(SRCS "main.c" "owner.c" "parse.c" "portrait.c" "brightness.c" "wifi.c" "serial.c"
                       PRIV_REQUIRES devui esp_app_format nvs_flash esp_wifi esp_netif esp_event esp_timer app_update
                                     esp_driver_ledc esp_driver_uart esp_hw_support
                       EMBED_TXTFILES "ca.pem")
devui_add_bundle(${COMPONENT_LIB} "${CMAKE_CURRENT_LIST_DIR}/../web" --product devui-estado --version 0.1.0)
