# The "Estado da placa" example (F1 T3.5, scope §17.2): the board's state on a page, each portrait with its time, and the
# LED's brightness by absolute value, "done" only after the owner task applied it.
cmake_minimum_required(VERSION 3.16)
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../ports/esp-idf")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# One lock file per target, as in examples/led (the component manager writes the target into it).
idf_build_set_property(DEPENDENCIES_LOCK "${CMAKE_CURRENT_LIST_DIR}/dependencies.lock.${IDF_TARGET}")
set(PROJECT_VER "0.1.0") # the app version in the portrait and in the HELLO (with no git in a container, the IDF says "1")
project(devui_estado)
