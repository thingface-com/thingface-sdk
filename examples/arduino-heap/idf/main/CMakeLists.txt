# The sketch (HeapAB.ino with the #include <Arduino.h> the Arduino builder adds), told its variant by build_ab.py
idf_component_register(SRCS "HeapAB.cpp" INCLUDE_DIRS "." REQUIRES arduino ThingFace esp_wifi esp_timer)
if(DEFINED HEAPAB_VARIANT)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE HEAPAB_VARIANT="${HEAPAB_VARIANT}"
                               HEAPAB_HOLD_BOOT=${HEAPAB_HOLD_BOOT})
endif()
