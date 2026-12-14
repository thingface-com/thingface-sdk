# The LED example of the F0 (T4.4, T4.7): the page of web/ embedded in the firmware, the LED driven by absolute state.
cmake_minimum_required(VERSION 3.16)
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../ports/esp-idf")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# One lock file per target: the component manager writes the target into it, so a single dependencies.lock changed at
# every build of another chip. git keeps the ESP32's and the S3's (the README says why).
idf_build_set_property(DEPENDENCIES_LOCK "${CMAKE_CURRENT_LIST_DIR}/dependencies.lock.${IDF_TARGET}")
project(devui_led)
