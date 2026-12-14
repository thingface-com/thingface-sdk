/* Improv in the example: the serial (F1 T2.17, improv.c) and the BLE (F2 T12.2, improv_ble.c), over one core
 * (improv_core.c). */
#ifndef IMPROV_H
#define IMPROV_H

#include "improv_core.h"

/* After the Wi-Fi starts: the console's serial is read here from now on (Improv, and the test controls' lines). */
void improv_start(void);
/* After the Wi-Fi starts: the BLE advertises Improv and the pairing code (CONFIG_EXAMPLE_IMPROV_BLE). */
void improv_ble_start(void);
/* Whether the BLE went off for good in this boot (it comes back only at the next boot, F2 decision 42 of 25/10). */
bool improv_ble_off_for_good(void);

#endif /* IMPROV_H */
