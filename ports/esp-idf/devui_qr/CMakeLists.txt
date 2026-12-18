# devui_qr (proposal 2026-12-17-wifi-pelo-celular of the hub, §3.9): the QR code of a text, for the product to draw.
# An optional component beside devui, with no dependency: devui_qr.c, which has no ESP-IDF header (tests/test_qr.c on
# the PC) and compiles Project Nayuki's encoder (qrcodegen/, MIT, NOTICE) inside it under the SDK's own names (never as
# a source of its own: LVGL carries the same encoder with the same names). A firmware that never calls it links none of
# it.
idf_component_register(
    SRCS "devui_qr.c"
    INCLUDE_DIRS "include")
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_LIST_DIR}")
# the SDK's code for size, as devui (-Os whatever the project's level)
if(NOT CONFIG_COMPILER_OPTIMIZATION_NONE)
    target_compile_options(${COMPONENT_LIB} PRIVATE -Os)
endif()
