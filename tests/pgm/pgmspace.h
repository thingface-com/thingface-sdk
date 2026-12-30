#ifndef DEVUI_TEST_PGMSPACE_H
#define DEVUI_TEST_PGMSPACE_H

/* The ESP8266 core's pgmspace.h on the PC (tests/test_pgm.c): what devui_config.h takes from it with DEVUI_PGM. The
 * texts stay in the RAM here (PSTR is the text itself); memcpy_P is the test's own, which reads the "flash" (a region
 * the test keeps unreadable, as the ESP8266's flash is to a byte read) and counts the reads. */

#include <stddef.h>
#include <string.h>

#define PSTR(s) (s)
#define strlen_P(s) strlen(s)
#ifdef __cplusplus
extern "C"
#endif
void *memcpy_P(void *dst, const void *src, size_t n);

#endif /* DEVUI_TEST_PGMSPACE_H */
