#ifndef DEVUI_COMPAT_SDKCONFIG_H
#define DEVUI_COMPAT_SDKCONFIG_H

/* devui.h reads its endpoint's options from the ESP-IDF's sdkconfig.h (devui.h, the frozen v1 API). The ESP8266's
 * Arduino core has none: there, the options come only from devui_arduino.h (devui_endpoint_local.h, the test) and
 * this file defines nothing. On every other target it is only the ESP-IDF's own header (see esp_err.h beside it). */

#if !defined(ARDUINO_ARCH_ESP8266)
#include <sdkconfig.h>
#endif

#endif /* DEVUI_COMPAT_SDKCONFIG_H */
