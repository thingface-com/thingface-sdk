# main/ca.pem holds the roots of the gateway of sdkconfig.local (test or staging); git ignores it. Empty, the firmware
# trusts the roots of its build (as examples/ola). No UI: the example has no page (devui_config_t.bundle NULL).
if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/ca.pem")
    file(WRITE "${CMAKE_CURRENT_LIST_DIR}/ca.pem" "")
endif()
idf_component_register(SRCS "main.c"
                       PRIV_REQUIRES devui comum esp_app_format esp_driver_uart esp_driver_usb_serial_jtag esp_event
                                    esp_netif nvs_flash
                       EMBED_TXTFILES "ca.pem")
