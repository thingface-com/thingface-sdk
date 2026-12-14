# The library as tools/pack_arduino.py packs it (staged into src/ by build_ab.py): the Arduino builder compiles src/
# recursively with src/ on the include path, and so does this component.
file(GLOB_RECURSE srcs "${CMAKE_CURRENT_LIST_DIR}/src/*.c" "${CMAKE_CURRENT_LIST_DIR}/src/*.cpp")
idf_component_register(SRCS ${srcs} INCLUDE_DIRS "src"
                       REQUIRES arduino esp-tls tcp_transport http_parser nvs_flash esp_timer mbedtls esp_event
                                esp_netif esp_wifi esp_partition app_update bootloader_support efuse)
