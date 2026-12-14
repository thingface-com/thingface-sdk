# Test firmware for the F3 T8.1 (vault mode measurements): X25519 vs ECDH P-256 in mbedTLS, the device side of a
# Noise XXpsk3 handshake, AEAD per message and RAM per session. Not part of the published SDK: the SDK's CMake, the
# ESP-IDF component and the Arduino package never take this folder. How to run it: README.md.
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# The numbers of the scope's §10.3 were taken with the IDF 5.5.5 (Mbed TLS 3.6.7); another IDF brings another mbedTLS
# and other numbers, so it builds but says so.
if(NOT "${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}.${IDF_VERSION_PATCH}" STREQUAL "5.5.5")
    message(WARNING "medicao-cofre: IDF ${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}.${IDF_VERSION_PATCH}, "
                    "the §10.3 numbers are from 5.5.5")
endif()
# No managed component here: the lock the component manager writes goes into the build folder, not into git.
idf_build_set_property(DEPENDENCIES_LOCK "${CMAKE_BINARY_DIR}/dependencies.lock")
project(medicao_cofre)
