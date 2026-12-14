# F2 T11.3: the Arduino core 3.3.12 as an ESP-IDF component (the way esp32-arduino-lib-builder builds the core's
# libraries), so the A/B can change one option of the core's sdkconfig at a time. build_ab.py stages this project with
# the core (components/arduino), the packed library (components/ThingFace/src) and the sketch (main/HeapAB.cpp).
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# one lock per target, as examples/led: the component manager writes the target into it
idf_build_set_property(DEPENDENCIES_LOCK "${CMAKE_CURRENT_LIST_DIR}/dependencies.lock.${IDF_TARGET}")
# arduino-cli passes the board's USB flags to every source (platform.txt, build.extra_flags.<chip>); the C3 of the test setup
# has only its native USB-Serial/JTAG, so Serial goes there (CDCOnBoot=cdc), in both builds of the A/B
if(HEAPAB_CDC_ON_BOOT)
    idf_build_set_property(COMPILE_DEFINITIONS "ARDUINO_USB_MODE=1" APPEND)
    idf_build_set_property(COMPILE_DEFINITIONS "ARDUINO_USB_CDC_ON_BOOT=1" APPEND)
endif()
project(heapab)
