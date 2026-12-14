/* The test controls of the example (F0 and F1), read from the NVS at boot when CONFIG_DEVUI_TEST_HOOKS is on: one
 * firmware per chip for every test, the controls changed over the serial (tools/teste_serial.py). None of this
 * belongs in a product; without the option, none of it is compiled. */
#ifndef CONTROLS_H
#define CONTROLS_H

#include "sdkconfig.h"

#if CONFIG_DEVUI_TEST_HOOKS
#include <stdbool.h>
#include <stdint.h>

#include "devui.h"

/* The namespace of the default NVS partition (never the key's own partition), shared with the port's hooks. */
#define CONTROLS_NAMESPACE "devui_test"
/* The SDK's NVS key of PAIR_BASE_URL (core/include/devui/devui_conn.h, DEVUI_STORE_PAIR_BASE_KEY). */
#define DEVUI_STORE_PAIR_BASE "devui.pairbase"

typedef struct {
    int burst;            /* F1 T2.1, T2.2: messages in a burst 1 s after a tab opens */
    int burst_size;       /* bytes of each (200) */
    bool drop_wifi;       /* T6.2: the Wi-Fi drops 20 s after the first time online */
    bool switch_ap;       /* T7.9: 20 s after the first time online, another AP of the same SSID */
    char change_ip[16];   /* T7.9: 20 s after the first time online, DHCP off and this static IP */
    bool dns_outage;      /* T7.9: no DNS for 60 s after the first IP */
    bool heap;            /* T7.1, T7.8: heap and stack every 5 s, 16 KB taken on purpose at 60 s */
    bool fragment;        /* T7.2: the heap fragmented on purpose at 90 s (with heap) */
    char ota_url[112];    /* T7.10: 30 s after the first time online, update the app from this URL */
    bool ota_starve;      /* T7.10: all but 20 KB of the heap held before the update */
    bool keygen_loop;     /* T7.5: a new key at each boot, 1000 boots (changes the device_id) */
    bool loop;            /* T7.4, T7.2: stop and start the SDK some seconds after each time online */
    int loop_cycles;      /* cycles of that loop (100; 0 = no end) */
    int loop_online_s;    /* seconds online in each cycle (2) */
    bool clear_floor;     /* T4.2: forget the clock floor at boot (the key stays) */
    bool clear_pair_base; /* F1 T2.17 (clear_base=1): forget the pairing base of the HELLO_ACK at boot */
    bool no_state;        /* F1 T2.7: the LED's state goes without DEVUI_STATE (the page sees meta.state false) */
    bool stall_ws;        /* T4.5: stall the WebSocket client each time online */
    bool tamper;          /* T5.4: a byte of the bundle changes after the SDK hashed it */
    bool no_radio;        /* T4.3: devui_start without the radio (the key must not be born) */
    bool no_adc_hold;     /* a chip without a radio (P4): cfg.adc_hold left NULL (the key must not be born) */
    bool ps_none;         /* T7.11: Wi-Fi power save off */
    bool no_11ax;         /* F1 T2.13: a chip with 802.11ax (C6) joins in b/g/n only */
    bool task_wdt;        /* decision of 14/10: devui_config_t.task_wdt on, the SDK's task in the Task WDT */
    int slow_cb_ms;       /* item 27 of 15/10 (slow_cb=N): each message's callback takes N ms and sends nothing */
    int64_t clock_s;      /* review of F1 T2.12 (clock=S): the system clock at S s since 1970, as an SNTP years ahead */
    bool cb_swap;         /* item 13 (c) of 15/10 (cb_swap=1): another task swaps the message callback without pause */
    int ble_window_s;     /* F2 ble-pos (ble_window=N): the BLE's window after the boot with an owner, N s instead of
                           * EXAMPLE_IMPROV_BLE_OWNER_WINDOW_S (the measurements of the heap after it) */
    bool ble_keep_mem;    /* F2 bt-mem (ble_keep_mem=1): the BLE off without esp_bt_mem_release (the control) */
    bool ble_again;       /* F2 bt-mem (ble_again=1): improv_ble_start again once the BLE is off (refused) */
} controls_t;

extern controls_t ctl;

void controls_load(void);                              /* after nvs_flash_init: reads, logs, starts the serial */
void controls_before_start(devui_config_t *cfg);       /* after wifi_start, before devui_start */
void controls_after_start(const devui_config_t *cfg);  /* after devui_start */
void controls_on_event(const devui_event_t *ev);
/* After devui_start: with cb_swap, the task that swaps the message callback; real is the example's own, which the
 * swapped ones call for a page's message (session 1 or above). */
void controls_swap_start(void (*real)(const devui_msg_t *m, void *ctx));
/* A line of the serial (improv.c reads it): "devui-test ...", "devui-test-press N", "devui-test-reset". */
void controls_command(char *line);
#endif

#endif /* CONTROLS_H */
