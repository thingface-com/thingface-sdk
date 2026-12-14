# Firmware de teste da T37.4 (OTA): os verificadores Ed25519 candidatos e o sha256 de 1 MB. Não faz parte do SDK
# publicado. Como compilar e rodar: ../README.md.
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
if(NOT "${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}.${IDF_VERSION_PATCH}" STREQUAL "5.5.5")
    message(WARNING "medicao (T37.4): IDF ${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}.${IDF_VERSION_PATCH}, "
                    "os números da proposta são do 5.5.5")
endif()
idf_build_set_property(DEPENDENCIES_LOCK "${CMAKE_BINARY_DIR}/dependencies.lock")
project(medicao_ota)
