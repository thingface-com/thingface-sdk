# O "veneno" da testes do OTA (T37.5): um app que entra em panic logo no boot, antes de qualquer confirmação, para
# provar a volta automática do bootloader (E1). Não faz parte do SDK publicado. Como compilar e gravar: ../README.md.
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(DEPENDENCIES_LOCK "${CMAKE_BINARY_DIR}/dependencies.lock")
project(veneno)
