# The "Chamar outro dispositivo" example (F3 B18 stage 4, TD.8): a board calls another by the alias of a link its owner
# made in the portal (devui_call), through its own connection, and answers the calls of the others (README.md).
cmake_minimum_required(VERSION 3.16)
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../ports/esp-idf" "${CMAKE_CURRENT_LIST_DIR}/../comum")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# One lock file per target, as in examples/led (the component manager writes the target into it).
idf_build_set_property(DEPENDENCIES_LOCK "${CMAKE_CURRENT_LIST_DIR}/dependencies.lock.${IDF_TARGET}")
set(PROJECT_VER "0.1.0") # the app version in the HELLO (with no git in a container, the IDF says "1")
project(devui_chamar_outro)
