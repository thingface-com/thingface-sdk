/* The deadlines of the app's calls in the ESP-IDF port (ports/esp-idf/devui/devui_waits.h; item 27 of the F1's
 * decisions of 15/10): each caller waits at least as long as its call can take in the SDK's task, so ESP_ERR_TIMEOUT
 * never comes back while the work still goes on. The send's worst case is worked out here from its rule (t_send in
 * devui_esp.c), not from the header's sum: room in the socket at any moment of the wait, then the locked part with what
 * is left of the wait, at least its minimum. devui.h must say the same numbers. The opening's wait (decision of 27/10):
 * the same in the three ports, and shorter than the gateway's. Arguments: the path of devui.h and the repository's. */

#include <stdio.h>
#include <stdlib.h>

#include "devui_test.h"
#include "devui_waits.h"

/* The longest a send takes in t_send: room at t (or never, and the connection is abandoned at the end of the wait). */
static uint32_t send_worst_ms(void)
{
    uint32_t t, worst = DEVUI_ESP_SEND_WAIT_MS; /* no room in the whole wait */
    for (t = 0; t <= DEVUI_ESP_SEND_WAIT_MS; t++) {
        uint32_t left = DEVUI_ESP_SEND_WAIT_MS - t;
        uint32_t locked = left < DEVUI_ESP_SEND_LOCKED_MS ? DEVUI_ESP_SEND_LOCKED_MS : left;
        if (t + locked > worst) {
            worst = t + locked;
        }
    }
    return worst;
}

/* at least a second for what is not a wait (the erase of the NVS, the app's callback, the task's turn) */
#define MARGIN_MS 1000u

static void deadlines_cover_the_worst_case(void)
{
    uint32_t send = send_worst_ms();
    CHECK(send == 12500u); /* 10 s for room, then 2.5 s inside the lock (seen on 14/10) */
    /* devui_pair_begin sends one PAIR */
    CHECK(devui_esp_call_wait_ms(false) >= send + MARGIN_MS);
    /* devui_factory_reset: the UNPAIR, then the wait for the closer (stuck with the client: its close frame waits for
     * the client's lock with no limit), then the erase */
    CHECK(devui_esp_call_wait_ms(true) >= send + DEVUI_ESP_CLOSE_WAIT_MS + MARGIN_MS);
    /* the reset waits for the closer longer than the closer waits for the server: a close that ends erases at once */
    CHECK(DEVUI_ESP_CLOSE_WAIT_MS > DEVUI_ESP_CLOSER_CLOSE_MS);
}

/* "up to 17.5 s" in devui.h, from the header's value */
static void devui_h_says(const char *text, uint32_t ms)
{
    char want[32];
    (void)snprintf(want, sizeof want, "up to %u.%u s", (unsigned)(ms / 1000u), (unsigned)(ms % 1000u / 100u));
    if (strstr(text, want) == NULL) {
        fprintf(stderr, "devui.h não diz \"%s\"\n", want);
        devui_test_failures++;
    }
}

static void devui_h_tells_them(const char *path)
{
    static char text[65536];
    size_t n;
    FILE *f = fopen(path, "rb");
    CHECK(f != NULL);
    if (f == NULL) {
        return;
    }
    n = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[n] = '\0';
    CHECK(DEVUI_ESP_CALL_WAIT_MS % 100 == 0 && DEVUI_ESP_RESET_WAIT_MS % 100 == 0); /* said with one decimal */
    devui_h_says(text, devui_esp_call_wait_ms(false));
    devui_h_says(text, devui_esp_call_wait_ms(true));
}

/* The text of the file root/rel, or NULL. */
static const char *read_in(const char *root, const char *rel)
{
    static char text[262144];
    char path[1024];
    size_t n;
    FILE *f;
    (void)snprintf(path, sizeof path, "%s/%s", root, rel);
    f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "sem %s\n", path);
        return NULL;
    }
    n = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[n] = '\0';
    return text;
}

/* The number after "#define <name> " in the file root/rel, or -1. */
static long define_in(const char *root, const char *rel, const char *name)
{
    char want[96];
    const char *text = read_in(root, rel), *at;
    if (text == NULL) {
        return -1;
    }
    (void)snprintf(want, sizeof want, "#define %s ", name);
    at = strstr(text, want);
    if (at == NULL) {
        fprintf(stderr, "%s não define %s\n", rel, name);
        return -1;
    }
    return strtol(at + strlen(want), NULL, 10);
}

/* Decision of 27/10 (the ESP32 front measured openings of 8.6 s and 16.5 s on a home network, and the gateway's 10 s
 * cut one, EOF and -0x7280 on the board): the TLS and the upgrade wait for the network 15 s in every port, less than
 * the 20 s the gateway gives each stage of the opening, so a board that stalls gives up and tries again first. */
static void the_opening_gives_up_before_the_gateway(const char *root)
{
    CHECK(DEVUI_ESP_OPEN_TIMEOUT_MS == 15000);
    CHECK(DEVUI_ESP_OPEN_TIMEOUT_MS < DEVUI_GATEWAY_OPENING_MS);
    CHECK(define_in(root, "arduino/src/devui_esp8266.cpp", "P_OPEN_TIMEOUT_MS") == DEVUI_ESP_OPEN_TIMEOUT_MS);
    CHECK(define_in(root, "ports/posix/devui_posix.c", "OPEN_TIMEOUT_S") * 1000 == DEVUI_ESP_OPEN_TIMEOUT_MS);
    /* the ESP-IDF port (and the Arduino core's, which compiles it unchanged) hands the header's value to the client */
    {
        const char *esp = read_in(root, "ports/esp-idf/devui/devui_esp.c");
        CHECK(esp != NULL && strstr(esp, "cfg.network_timeout_ms = DEVUI_ESP_OPEN_TIMEOUT_MS;") != NULL);
    }
}

/* The TCP keep-alive (18/12/2026): a customer's router forgot an idle connection between 240 s and 270 s, and the board
 * fell every ~6 min with no tab open. Both board ports turn it on with the same numbers, and the probe goes out well
 * before the shortest NAT measured and before the gateway's idle ping (180 s). */
static void the_keep_alive_beats_the_nat(const char *root)
{
    const char *text;
    CHECK(DEVUI_TCP_KEEPALIVE_IDLE_S < 240 && DEVUI_TCP_KEEPALIVE_IDLE_S < 180);
    CHECK(DEVUI_TCP_KEEPALIVE_INTVL_S > 0 && DEVUI_TCP_KEEPALIVE_COUNT > 0);
    CHECK(define_in(root, "arduino/src/devui_esp8266.cpp", "P_TCP_KEEPALIVE_IDLE_S") == DEVUI_TCP_KEEPALIVE_IDLE_S);
    CHECK(define_in(root, "arduino/src/devui_esp8266.cpp", "P_TCP_KEEPALIVE_INTVL_S") == DEVUI_TCP_KEEPALIVE_INTVL_S);
    CHECK(define_in(root, "arduino/src/devui_esp8266.cpp", "P_TCP_KEEPALIVE_COUNT") == DEVUI_TCP_KEEPALIVE_COUNT);
    text = read_in(root, "arduino/src/devui_esp8266.cpp");
    CHECK(text != NULL && strstr(text, "t->tcp.keepAlive(P_TCP_KEEPALIVE_IDLE_S, P_TCP_KEEPALIVE_INTVL_S, P_TCP_KEEPALIVE_COUNT);") != NULL);
    text = read_in(root, "ports/esp-idf/devui/devui_esp.c");
    CHECK(text != NULL && strstr(text, "esp_transport_ssl_set_keep_alive(c->ssl, &keep_alive);") != NULL);
    CHECK(text != NULL && strstr(text, ".keep_alive_idle = DEVUI_TCP_KEEPALIVE_IDLE_S,") != NULL);
}

/* devui_stop's STOPPED (11/11): it waits for the closer that gives the client's memory back, but never longer than the
 * cap. A closer that ends normally (its close, then the destroy up to the network timeout) always beats the cap, so the
 * cap never cuts one; a closer stuck in the destroy (the WebSocket task stuck: no limit) does not hold STOPPED past it.
 * The control (tests/CMakeLists.txt, waits_stop_no_cap) builds this with DEVUI_TEST_STOP_NO_CAP and must fail here. The
 * port must also check it at each turn of its task, and devui.h must give the cap in seconds. */
static void a_stuck_closer_never_holds_stopped(const char *root, const char *devui_h)
{
    char want[32];
    const char *esp;
    CHECK(DEVUI_ESP_STOP_WAIT_MAX_MS > DEVUI_ESP_CLOSER_CLOSE_MS + DEVUI_ESP_OPEN_TIMEOUT_MS);
    CHECK(devui_esp_stop_due(0, 0));                                        /* no closer: at once */
    CHECK(!devui_esp_stop_due(1, 0));                                       /* a closer running: wait */
    CHECK(!devui_esp_stop_due(1, DEVUI_ESP_CLOSER_CLOSE_MS + DEVUI_ESP_OPEN_TIMEOUT_MS)); /* a slow normal one */
    CHECK(devui_esp_stop_due(1, DEVUI_ESP_STOP_WAIT_MAX_MS));               /* stuck: at the cap, anyway */
    CHECK(devui_esp_stop_due(2, 3600000u));                                 /* and long after it */
    /* devui.h first: it is in read_in's buffer, which the next read_in overwrites */
    (void)snprintf(want, sizeof want, "anyway %u s after the stop", (unsigned)(DEVUI_ESP_STOP_WAIT_MAX_MS / 1000));
    CHECK(DEVUI_ESP_STOP_WAIT_MAX_MS % 1000 == 0);
    CHECK(devui_h != NULL && strstr(devui_h, want) != NULL);
    esp = read_in(root, "ports/esp-idf/devui/devui_esp.c");
    CHECK(esp != NULL && strstr(esp, "        stop_owed_check();\n") != NULL);
    CHECK(esp != NULL && strstr(esp, "s.stop_at = esp_timer_get_time();") != NULL);
}

/* The program's wait for a request (devui_thing_wait): never a loop that does not yield, and never cut short by an overflow. */
static void a_short_wait_still_yields(const char *root)
{
    const char *esp = read_in(root, "ports/esp-idf/devui/devui_esp.c");
    CHECK(esp != NULL && strstr(esp, "ticks = devui_esp_wait_ticks(wait_ms, configTICK_RATE_HZ);") != NULL);
    /* the time counts from after the first loop, and the first sleep is the whole wait: a slow loop leaves none of it */
    CHECK(esp != NULL && strstr(esp, "start, left = ticks;\n    if (c == NULL || c != thing.c) {\n"
                                     "        vTaskDelay(ticks);\n        return;\n    }\n    if (devui_conn_thing_loop(&thing.t)) {\n        return;\n    }\n"
                                     "    start = xTaskGetTickCount();") != NULL);
    CHECK(devui_esp_wait_ticks(0, 100) == 0 && devui_esp_wait_ticks(1, 100) == 1 && devui_esp_wait_ticks(9, 100) == 1);
    CHECK(devui_esp_wait_ticks(10, 100) == 1 && devui_esp_wait_ticks(25, 100) == 2 && devui_esp_wait_ticks(50, 1000) == 50);
    CHECK(devui_esp_wait_ticks(86400000u, 1000) == 86400000u && devui_esp_wait_ticks(86400000u, 100) == 8640000u);
    CHECK(devui_esp_wait_ticks(UINT32_MAX, 1000) == UINT32_MAX && devui_esp_wait_ticks(UINT32_MAX, 10000) == UINT32_MAX);
}

int main(int argc, char **argv)
{
    deadlines_cover_the_worst_case();
    CHECK(argc == 3);
    if (argc == 3) {
        devui_h_tells_them(argv[1]);
        the_opening_gives_up_before_the_gateway(argv[2]);
        a_short_wait_still_yields(argv[2]);
        the_keep_alive_beats_the_nat(argv[2]);
        a_stuck_closer_never_holds_stopped(argv[2], read_in(argv[2], "ports/esp-idf/devui/include/devui.h"));
    }
    return TEST_RESULT();
}
