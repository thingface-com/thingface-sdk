# The SDK comes only from the dependency of main/idf_component.yml (F1 T2.14): no EXTRA_COMPONENT_DIRS.
idf_component_register(SRCS "hello.c" "wifi_connect.c"
                       PRIV_REQUIRES nvs_flash esp_wifi esp_netif esp_event)
# the page of web/, packed into the flash; the SDK takes it when the config names no bundle (scope §6.3)
devui_add_bundle(web)
