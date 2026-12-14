/* The app's Wi-Fi in the F2 examples (the SDK never touches it: devui.h). */
#ifndef EXEMPLO_WIFI_H
#define EXEMPLO_WIFI_H

/* Station mode: the menuconfig's network when it has an SSID (written over the NVS), else the one the Wi-Fi driver
 * kept in the NVS. After a drop, or an attempt that failed, it joins again after a wait drawn in the upper half of a
 * ceiling that doubles from 1 s to 30 s; an IP zeroes the count. Call it after nvs_flash_init() and before
 * devui_start(): the SDK's key is born with the radio on (scope §6.12). Aborts on an error of the ESP-IDF. */
void exemplo_wifi_start(void);

#endif /* EXEMPLO_WIFI_H */
