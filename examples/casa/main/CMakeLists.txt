idf_component_register(SRCS "main.c"
                       PRIV_REQUIRES devui comum nvs_flash esp_driver_gpio esp_driver_ledc esp_timer)
devui_add_schema(casa.json) # casa.h, for main.c, and web/casa.js, for the page
devui_add_bundle(web)       # the page, in the firmware
