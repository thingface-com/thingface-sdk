# The OTA example (P87, T39.5): the remote firmware update of devui_ota with the app's three hooks (README.md).
cmake_minimum_required(VERSION 3.16)
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../ports/esp-idf" "${CMAKE_CURRENT_LIST_DIR}/../comum")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# One lock file per target, as in examples/led (the component manager writes the target into it).
idf_build_set_property(DEPENDENCIES_LOCK "${CMAKE_CURRENT_LIST_DIR}/dependencies.lock.${IDF_TARGET}")
# The version the HELLO and the portal show, and the one a release of this example carries: raise it for each release
# uploaded to the portal (the portal reads it from the image's header). -D OTA_VERSION=0.1.1 builds another one
# without editing this file.
if(NOT DEFINED OTA_VERSION)
    set(OTA_VERSION "0.1.0")
endif()
set(PROJECT_VER "${OTA_VERSION}")
project(devui_ota_exemplo)
