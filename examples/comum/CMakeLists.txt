# What the F2 examples (examples/ola, formulario, painel) share and that is not the SDK: the app's Wi-Fi (exemplo_wifi.c),
# the menuconfig of the network and of the gateway (Kconfig), and the few JSON fields they read (json_campos.c, also
# copied into the Arduino examples). Each example takes it with EXTRA_COMPONENT_DIRS, as it takes the SDK's port.
idf_component_register(SRCS "exemplo_wifi.c" "json_campos.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES esp_wifi esp_netif esp_event esp_timer)
