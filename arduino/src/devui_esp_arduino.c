/* The ESP-IDF port of the SDK (ports/esp-idf/devui/devui_esp.c), compiled unchanged inside the Arduino core (F2 T11.1):
 * tools/pack_arduino.py copies it as devui/devui_esp.c.inc, beside devui.h, so only this wrapper is a source. The
 * wrapper gives it what the component's CMakeLists.txt and Kconfig give it on ESP-IDF: the build date
 * (devui_build_epoch.h, written by the packer from the SDK's newest commit, cmake/DevuiBuildEpoch.cmake), the Kconfig
 * values (devui_arduino.h) and the log level. The core 3.3.x is built with CONFIG_LOG_MAXIMUM_LEVEL at ERROR, which
 * would compile the SDK's warnings out; DevUI.begin lets them through at run time. The pairing code's line, an INFO,
 * goes to DevUI.cpp through DEVUI_PAIR_LINE_HOOK (the port's l_write). */

#if !defined(ARDUINO_ARCH_ESP8266) /* the ESP8266 has a port of its own, devui_esp8266.cpp (F2) */
#include "devui_build_epoch.h"
#include "devui_arduino.h"
/* WARN; a test firmware may ask for more with -DDEVUI_ARDUINO_LOG_LEVEL=3 (INFO: the connection's lines, as on
 * ESP-IDF; tools/placa-com-tela) */
#ifndef DEVUI_ARDUINO_LOG_LEVEL
#define DEVUI_ARDUINO_LOG_LEVEL 2
#endif
#define LOG_LOCAL_LEVEL DEVUI_ARDUINO_LOG_LEVEL
/* the pairing code's contract line, an INFO the level above drops: DevUI.cpp prints it on Serial (F2 T12.9e) */
void devui_arduino_pair_line(const char *line);
#define DEVUI_PAIR_LINE_HOOK devui_arduino_pair_line
/* and the INFO lines of the build's trust (the order keys, the TRUST_ORDER handler on: F3 T0.4), the same way */
void devui_arduino_info_line(const char *line);
#define DEVUI_INFO_LINE_HOOK devui_arduino_info_line
/* and the begin of a schema's program (thing.begin, devui_thing_begin): DevUI.begin's own, which starts the serial, tells the
 * pairing code there and says what it has to say of the partition table */
#include "devui/devui.h"
devui_err_t devui_arduino_start(const devui_config_t *cfg);
#define DEVUI_THING_START devui_arduino_start
#include "devui/devui_esp.c.inc"
#else
typedef int devui_esp_arduino_not_here; /* a translation unit may not be empty (C99) */
#endif
