idf_component_register(SRCS "main.c" "everest_x25519.c"
                       PRIV_REQUIRES mbedtls esp_timer esp_hw_support heap spi_flash)

set(everest "${IDF_PATH}/components/mbedtls/mbedtls/3rdparty/everest")
set_source_files_properties(everest_x25519.c PROPERTIES
    INCLUDE_DIRECTORIES "${everest}/library;${everest}/include/everest;${everest}/include/everest/kremlib;${everest}/include;${IDF_PATH}/components/mbedtls/mbedtls/library"
    COMPILE_OPTIONS "-Wno-error;-w")
