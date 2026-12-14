/* The roots of the package's endpoint (devui_endpoint_local.h, see devui_arduino.h), under the symbol the port
 * reads: on ESP-IDF the component's CMakeLists.txt embeds the PEM file of CONFIG_DEVUI_ENDPOINT_ROOTS with it. */

#include "devui_arduino.h"

/* not on the ESP8266: its port (devui_esp8266.cpp) keeps the roots of the endpoint in the flash itself; nor with
 * devui_trust_gen.h (DEVUI_TRUST_GEN, F3 T0.4), whose block of roots the port reads instead (devui_esp.c) */
#if CONFIG_DEVUI_ENDPOINT_TEST && !defined(ARDUINO_ARCH_ESP8266) && !DEVUI_TRUST_GEN
const char devui_arduino_endpoint_roots[] __asm__("_binary_devui_endpoint_roots_pem_start") = DEVUI_ENDPOINT_ROOTS_PEM;
#else
typedef int devui_arduino_no_test_endpoint; /* a translation unit may not be empty (C99) */
#endif
