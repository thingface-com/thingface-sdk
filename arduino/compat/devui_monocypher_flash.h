#ifndef DEVUI_MONOCYPHER_FLASH_H
#define DEVUI_MONOCYPHER_FLASH_H

/* Where the Arduino library keeps the two tables of the firmware's Ed25519 check on the ESP8266 (Monocypher 4.0.2:
 * b_window, 960 B, and SHA-512's K, 640 B). The core puts every constant in the RAM (.rodata); with this attribute the
 * two stay in the flash, beside the code that reads them. tools/pack_arduino.py puts this file in src/devui/ and adds
 * the attribute to the package's copy of Monocypher (MONOCYPHER_FLASH there): the only change to it, and none to
 * ports/esp-idf/devui_ota/monocypher. On every other target the attribute is empty, and the code is the same.
 *
 * Why it is safe: the ESP8266 reads its flash only by aligned words of 32 bits, and both tables are read only that way
 * (b_window is made of int32_t, K of uint64_t, two words each); a table read by bytes must never take this attribute.
 * The cache of the flash is on whenever they are read, since the code that reads them runs from the flash too.
 *
 * It includes monocypher-ed25519.h, which includes monocypher.h: each of the two sources includes this file in the
 * place of its own header. */
#include "monocypher-ed25519.h"

#if defined(ARDUINO_ARCH_ESP8266)
#define DEVUI_MONOCYPHER_FLASH __attribute__((section(".irom.text.devui_monocypher")))
#else
#define DEVUI_MONOCYPHER_FLASH
#endif

#endif /* DEVUI_MONOCYPHER_FLASH_H */
