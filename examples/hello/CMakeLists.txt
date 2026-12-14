# The hello world of scope §6.3 (F1 T2.9), and the project that consumes the SDK only by its declared dependency
# (F1 T2.14): main/idf_component.yml, no EXTRA_COMPONENT_DIRS.
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# The lock goes to the build folder: it names the SDK by an absolute path (override_path), different on each machine.
# What it resolves from the Registry is checked against components.pinned by tools/check_lock.py
# (tools/ci_idf_hello.sh): a component that changes version without a request fails the check (the lesson of an
# earlier product's idf_component.yml).
idf_build_set_property(DEPENDENCIES_LOCK "${CMAKE_BINARY_DIR}/dependencies.lock")
project(devui_hello)
