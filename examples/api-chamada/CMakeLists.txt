# The "Chamada pela API" example (F3 B18, TA.7): a board that calls another device through the cloud's HTTP API
# (POST /v1/devices/{id}/messages with a device key), by esp_http_client and the IDF's certificate bundle (README.md).
# It does not run the SDK: the caller only needs HTTPS. examples/comum gives it the Wi-Fi of the other examples.
cmake_minimum_required(VERSION 3.16)
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../comum")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# No managed component: the lock, when the component manager writes one, goes to the build folder (as examples/hello).
idf_build_set_property(DEPENDENCIES_LOCK "${CMAKE_BINARY_DIR}/dependencies.lock")
set(PROJECT_VER "0.1.0")
project(devui_api_chamada)
