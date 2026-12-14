/* The hello world of scope §6.3 (F1 T2.9), copied as it is there, byte for byte, between the two marks below; only
 * the includes above them are this file's. The Wi-Fi is the app's (wifi_connect.c), and the UI comes from
 * devui_add_bundle(web) in main/CMakeLists.txt: DEVUI_CONFIG_DEFAULT() names no bundle, and the SDK takes the one the
 * build embedded. tests/api/ compiles this same file on the PC against the header (tests/CMakeLists.txt). */
#include "devui.h"
#include "nvs_flash.h"

void wifi_connect(void);

/* ---- scope §6.3 ---- */
static void on_msg(const devui_msg_t *m, void *ctx) {
    devui_send(m->session, m->data, m->len, m->flags & DEVUI_TEXT);   /* eco */
}
void app_main(void) {
    nvs_flash_init(); wifi_connect();                /* o Wi-Fi é do app */
    devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
    devui_on_message(on_msg, NULL);
    devui_start(&cfg);
}
/* ---- end ---- */
