#ifndef DEVUI_ARDUINO_H
#define DEVUI_ARDUINO_H

/* The ESP-IDF port of the SDK built inside the Arduino core (F2 T11.1): what the component's Kconfig and CMakeLists.txt
 * give the port on ESP-IDF, here as macros. DevUI.h and the port's wrapper include it before devui.h, so the sketch
 * and the SDK see the same endpoint. On the ESP8266 (devui_esp8266.cpp, F2) there is no ESP-IDF and no sdkconfig.h:
 * only the endpoint of the test setup below applies there. */

#if !defined(ARDUINO_ARCH_ESP8266)
#include "sdkconfig.h"
#endif

/* The Kconfig of ports/esp-idf/devui, with its defaults; a build may set them with -D. */
#ifndef CONFIG_DEVUI_TASK_STACK
#define CONFIG_DEVUI_TASK_STACK 6144
#endif
#ifndef CONFIG_DEVUI_WS_TASK_STACK
#define CONFIG_DEVUI_WS_TASK_STACK 6144
#endif

/* The endpoint and its roots, as CONFIG_DEVUI_ENDPOINT_TEST on ESP-IDF (the port's build roots): tools/pack_arduino.py
 * writes devui_endpoint_local.h into every package (CONFIG_DEVUI_ENDPOINT_TEST, _HOST, _PORT and
 * DEVUI_ENDPOINT_ROOTS_PEM), never versioned. By default it names the production, gw-v1.thingface.com:443, with the
 * roots its gateway presents (trust/release/roots.pem, the ceremony TM.8 of 19/11/2026); with
 * `--endpoint HOST:PORT --roots FILE`, a test setup's or a self-host's. Without the file, a board has no roots and never
 * connects ("sem raízes de confiança"). */
#if defined(__has_include)
#if __has_include("devui_endpoint_local.h")
#include "devui_endpoint_local.h"
#endif
#endif

/* The trust orders (F3 T0.4): the package writes devui_trust_gen.h beside it (tools/pack_arduino.py, by the header of
 * tools/devui_trust.py: the same roots and the three order keys of scope §10.5), and, as the component's
 * cmake/DevuiTrust.cmake on ESP-IDF, the port then compiles the TRUST_ORDER handler in (DEVUI_TRUST_GEN). Not on the
 * ESP8266, which takes no trust orders (it is flashed again). */
#if defined(__has_include) && !defined(ARDUINO_ARCH_ESP8266)
#if __has_include("devui_trust_gen.h")
#define DEVUI_TRUST_GEN 1
#endif
#endif

#endif /* DEVUI_ARDUINO_H */
