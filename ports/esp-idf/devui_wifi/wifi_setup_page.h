/* The page the board serves on its own network (devui_wifi): page/index.html in gzip, in wifi_setup_page.c, which
 * tools/wifi_page.py writes and checks. */
#ifndef WIFI_SETUP_PAGE_H
#define WIFI_SETUP_PAGE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

extern const uint8_t ws_page_gz[];
extern const size_t ws_page_gz_len;

#ifdef __cplusplus
}
#endif

#endif /* WIFI_SETUP_PAGE_H */
