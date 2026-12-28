/* The board's end of the binary contract (core/src/devui_contract.c; contrato-1.md, P95): the messages of contrato-1.vec
 * (a byte-for-byte copy of the hub's), driven through the engine's own calls; the rules one by one; and hours of a board
 * with a cloud that loses connections, refuses, asks to retry and confirms late, against a model of what each side has.
 *
 * Usage: test_contract <path to contrato-1.vec> [seed of the simulation] */
#include <math.h>
#include <stddef.h>
#include <stdlib.h>

#include "devui/devui_contract.h"
#include "devui/devui_proto.h"
#include "devui_test.h"

#ifdef DEVUI_PGM
/* tests/pgm/pgmspace.h: here the tables stay in the RAM, and what matters is that the engine reads them by this */
static unsigned long flash_reads;
void *memcpy_P(void *dst, const void *src, size_t n)
{
    flash_reads++;
    return memcpy(dst, src, n);
}
#endif

#define CLOUD DEVUI_CONTRACT_CLOUD
#define LOCAL DEVUI_CONTRACT_LOCAL
#define S DEVUI_CF_SCREEN
#define H DEVUI_CF_HISTORY
#define U DEVUI_CF_URGENT
#define N DEVUI_CF_NULL
#define COUNT(a) (uint16_t)(sizeof(a) / sizeof((a)[0]))
#define MAX_ROOM 8192u

/* ---- the three contracts of the vectors ---------------------------------------------------------------------------- */

typedef struct {
    float temperature;
    struct {
        bool relay;
        uint8_t state;
        uint16_t wait_s;
    } heat;
    uint32_t uptime_s;
    int8_t wifi_rssi;
    uint8_t ip[4];
    char note[13];
} full_t;
static const devui_contract_field_t full_fields[] = {
    {offsetof(full_t, temperature), 10, 100, 0, DEVUI_CT_DECIMAL, S | H | N},
    {offsetof(full_t, heat.relay), 0, 1, 0, DEVUI_CT_BOOL, S | H | U},
    {offsetof(full_t, heat.state), 0, 1, 3, DEVUI_CT_ENUM, S | U},
    {offsetof(full_t, heat.wait_s), 0, 1, 0, DEVUI_CT_COUNTDOWN, S},
    {offsetof(full_t, uptime_s), 0, 1, 0, DEVUI_CT_COUNTUP, S},
    {offsetof(full_t, wifi_rssi), 4, 1, 0, DEVUI_CT_INT8, S},
    {offsetof(full_t, ip), 0, 1, 0, DEVUI_CT_IPV4, S},
    {offsetof(full_t, note), 0, 1, 12, DEVUI_CT_TEXT, S},
};

typedef struct {
    float power;
    bool presence;
    struct {
        uint16_t len;
        uint8_t data[64];
    } raw;
    double total;
} private_t;
static const devui_contract_field_t private_fields[] = {
    {offsetof(private_t, power), 0x3F000000u, 1, 0, DEVUI_CT_FLOAT, S | H},
    {offsetof(private_t, presence), 0, 1, 0, DEVUI_CT_BOOL, H},
    {offsetof(private_t, raw), 0, 1, 64, DEVUI_CT_BYTES, H},
    {offsetof(private_t, total), 0, 1000, 0, DEVUI_CT_DECIMAL32, S},
};

typedef struct {
    int8_t i8;
    uint8_t u8;
    int16_t i16;
    uint16_t u16;
    int32_t i32;
    uint32_t u32;
    float f, d, dn;
    double d32;
    struct {
        uint16_t len;
        uint8_t data[3900];
    } b;
    char t[5];
} types_t;
static const devui_contract_field_t types_fields[] = {
    {offsetof(types_t, i8), 0, 1, 0, DEVUI_CT_INT8, S},          {offsetof(types_t, u8), 0, 1, 0, DEVUI_CT_UINT8, S},
    {offsetof(types_t, i16), 0, 1, 0, DEVUI_CT_INT16, S},        {offsetof(types_t, u16), 0, 1, 0, DEVUI_CT_UINT16, S},
    {offsetof(types_t, i32), 0, 1, 0, DEVUI_CT_INT32, S},        {offsetof(types_t, u32), 0, 1, 0, DEVUI_CT_UINT32, S},
    {offsetof(types_t, f), 0, 1, 0, DEVUI_CT_FLOAT, S},          {offsetof(types_t, d), 0, 10, 0, DEVUI_CT_DECIMAL, S},
    {offsetof(types_t, dn), 0, 1, 0, DEVUI_CT_DECIMAL, S | N},   {offsetof(types_t, d32), 0, 1000000, 0, DEVUI_CT_DECIMAL32, S | N},
    {offsetof(types_t, b), 0, 1, 3900, DEVUI_CT_BYTES, S},       {offsetof(types_t, t), 0, 1, 4, DEVUI_CT_TEXT, S},
};

static uint32_t work_full[(DEVUI_CONTRACT_WORK(28u, 3u, 8u) + 3u) / 4u], ring_full[512];
static uint32_t work_private[(DEVUI_CONTRACT_WORK(8u, 71u, 4u) + 3u) / 4u];
static uint32_t work_types[(DEVUI_CONTRACT_WORK(3938u, 0u, 12u) + 3u) / 4u];

static devui_contract_t full = {"thermostat", full_fields, COUNT(full_fields), 2, {0}, {2000, 30000, 60000, 0, 120000, 0, 0, 0, 1},
                                sizeof(full_t), 3, false, false, false, work_full, sizeof work_full, ring_full, 2048};
static devui_contract_t private_ = {"energy", private_fields, COUNT(private_fields), 7, {0}, {4000, 10000, 20000, 300000, 2000, 60000, 20, 0, 0},
                                    sizeof(private_t), 71, true, true, true, work_private, sizeof work_private, NULL, 0};
static devui_contract_t types = {"types", types_fields, COUNT(types_fields), 65535, {0}, {500, 30000, 60000, 0, 0, 0, 0, 0, 0},
                                 sizeof(types_t), 0, false, false, false, work_types, sizeof work_types, NULL, 0};

/* ---- helpers --------------------------------------------------------------------------------------------------------- */

static devui_contract_engine_t eng;
static uint8_t msg[MAX_ROOM];
static devui_contract_msg_t m;

static bool next(uint64_t now)
{
    return devui_contract_next(&eng, msg, sizeof msg, 4086, 2048, true, now, &m);
}

/* next() and everybody it was for took it */
static bool go(uint64_t now)
{
    const bool any = next(now);
    if (any) {
        devui_contract_sent(&eng, m.to, now);
    }
    return any;
}

static void answer(uint8_t result, uint8_t watch, uint64_t now)
{
    devui_contract_down_t d;
    memset(&d, 0, sizeof d);
    d.has_result = d.has_watch = true;
    d.result = result;
    d.watch = watch;
    CHECK(devui_contract_received(&eng, &d, now));
}

/* A connection with everything accepted: the CONTRACT goes at `now`. */
static void connect_ok(uint8_t watch, uint64_t utc, uint64_t now)
{
    devui_contract_online(&eng, true, utc, now);
    CHECK(go(now) && m.frame == DEVUI_CONTRACT_FRAME_CONTRACT && m.to == CLOUD);
    answer(DEVUI_CONTRACT_OK, watch, now);
}

static devui_contract_status_t status(void)
{
    devui_contract_status_t s;
    devui_contract_status(&eng, &s);
    return s;
}

static uint32_t hex(const char *s, uint8_t *out, uint32_t cap)
{
    uint32_t n = 0;
    unsigned v;
    while (n < cap && sscanf(s, "%2x", &v) == 1) {
        out[n++] = (uint8_t)v;
        s += 2;
    }
    return n;
}

static bool is(const uint8_t *a, uint32_t n, const char *want)
{
    static uint8_t w[MAX_ROOM];
    const uint32_t k = hex(want, w, sizeof w);
    if (k == n && memcmp(a, w, n) == 0) {
        return true;
    }
    fprintf(stderr, "  want %s\n  got  ", want);
    for (uint32_t i = 0; i < n && i < 200; i++) {
        fprintf(stderr, "%02x", a[i]);
    }
    fprintf(stderr, "\n");
    return false;
}

/* ---- the vectors ----------------------------------------------------------------------------------------------------- */

/* The value of a key of the vectors' compact JSON (no key is the end of another's in them). */
static const char *key(const char *json, const char *k)
{
    char q[64];
    snprintf(q, sizeof q, "\"%s\":", k);
    const char *p = strstr(json, q);
    return p != NULL ? p + strlen(q) : NULL;
}

static double number_of(const char *json, const char *k)
{
    const char *p = key(json, k);
    return p == NULL || *p == 'n' ? (double)NAN : *p == 't' ? 1 : *p == 'f' ? 0 : strtod(p, NULL);
}

/* A string of the JSON, its \u00xx in UTF-8 */
static void text_of(const char *json, const char *k, char *out, size_t cap)
{
    const char *p = key(json, k);
    size_t n = 0;
    memset(out, 0, cap);
    for (p = p != NULL ? p + 1 : ""; *p != 0 && *p != '"' && n + 2 < cap;) {
        unsigned v;
        if (*p == '\\' && sscanf(p, "\\u%4x", &v) == 1) {
            out[n++] = (char)(0xC0u | v >> 6);
            out[n++] = (char)(0x80u | (v & 0x3Fu));
            p += 6;
        } else {
            out[n++] = *p++;
        }
    }
}

static void full_of(const char *j, full_t *s)
{
    char t[32];
    unsigned ip[4];
    memset(s, 0, sizeof *s);
    s->temperature = (float)number_of(j, "temperature");
    if (number_of(j, "temperature") == -0.005) {
        /* -0.005 is the half of a step in the vectors' double, and just below it in the state's float: the next one */
        s->temperature = nextafterf(s->temperature, -1);
    }
    s->heat.relay = number_of(j, "heat.relay") != 0;
    text_of(j, "heat.state", t, sizeof t);
    s->heat.state = strcmp(t, "on") == 0 ? 2 : strcmp(t, "waiting") == 0 ? 1 : 0;
    s->heat.wait_s = (uint16_t)number_of(j, "heat.wait_s");
    s->uptime_s = (uint32_t)number_of(j, "uptime_s");
    s->wifi_rssi = (int8_t)number_of(j, "wifi_rssi");
    text_of(j, "ip", t, sizeof t);
    CHECK(sscanf(t, "%u.%u.%u.%u", &ip[0], &ip[1], &ip[2], &ip[3]) == 4);
    for (int i = 0; i < 4; i++) {
        s->ip[i] = (uint8_t)ip[i];
    }
    text_of(j, "note", t, sizeof t);
    memcpy(s->note, t, sizeof s->note); /* one longer than max fills it with no NUL */
}

static void private_of(const char *j, private_t *s)
{
    char t[256];
    memset(s, 0, sizeof *s);
    s->power = (float)number_of(j, "power");
    s->presence = number_of(j, "presence") != 0;
    text_of(j, "raw", t, sizeof t);
    s->raw.len = (uint16_t)hex(t, s->raw.data, sizeof s->raw.data);
    s->total = number_of(j, "total");
}

static void types_of(const char *j, types_t *s)
{
    char t[32];
    memset(s, 0, sizeof *s);
    s->i8 = (int8_t)number_of(j, "int8");
    s->u8 = (uint8_t)number_of(j, "uint8");
    s->i16 = (int16_t)number_of(j, "int16");
    s->u16 = (uint16_t)number_of(j, "uint16");
    s->i32 = (int32_t)number_of(j, "int32");
    s->u32 = (uint32_t)number_of(j, "uint32");
    s->f = (float)number_of(j, "f");
    s->d = (float)number_of(j, "d");
    s->dn = (float)number_of(j, "dn");
    s->d32 = number_of(j, "d32");
    text_of(j, "t", t, sizeof t);
    memcpy(s->t, t, sizeof s->t);
}

/* Another value in each field the vector says that changed, for the state before it. */
static void unlike(const char *changed, full_t *f, private_t *p, types_t *t)
{
    if (strstr(changed, "\"wifi_rssi\"")) f->wifi_rssi = 0;
    if (strstr(changed, "\"temperature\"")) f->temperature = 99;
    if (strstr(changed, "\"note\"")) memcpy(f->note, "other", 6);
    if (strstr(changed, "\"power\"")) p->power = -1;
    if (strstr(changed, "\"d\"")) t->d = 5;
    if (strstr(changed, "\"f\"")) t->f = 5;
    if (strstr(changed, "\"dn\"")) t->dn = 5;
}

/* One message of the vectors, by the engine's calls. What only years of use would bring (the numbers, the reference
 * time) is put in the engine by hand. */
static void vector(const char *name, const char *cn, const char *state, const char *write, const char *bytes, const char *tabs)
{
    static full_t f, f0;
    static private_t p, p0;
    static types_t t, t0;
    const devui_contract_t *c = strcmp(cn, "full") == 0 ? &full : strcmp(cn, "private") == 0 ? &private_ : &types;
    const void *now_state = c == &full ? (void *)&f : c == &private_ ? (void *)&p : (void *)&t;
    const void *old_state = c == &full ? (void *)&f0 : c == &private_ ? (void *)&p0 : (void *)&t0;
    const char *k = key(write, "kind") + 1, *smp = key(write, "sample"), *chg = key(write, "changed");
    const bool whole = strncmp(k, "whole", 5) == 0, none = strncmp(k, "none", 4) == 0;
    const bool plain = strncmp(k, "same", 4) == 0 && smp == NULL;
    const uint16_t number = (uint16_t)number_of(write, "number");
    const uint32_t series = key(write, "series") ? (uint32_t)number_of(write, "series") : 0;
    const int before = devui_test_failures;
    uint64_t at = 1000000, then;
    uint32_t sn = 0, when = 0;
    char *want = malloc(strlen(bytes) + 1);
    strcpy(want, bytes);

    if (c == &full) full_of(state, &f);
    if (c == &private_) private_of(state, &p);
    if (c == &types) types_of(state, &t);
    f0 = f;
    p0 = p;
    t0 = t;
    if (chg != NULL) unlike(chg, &f0, &p0, &t0);
    if (smp != NULL) {
        char *end;
        sn = (uint32_t)strtoul(smp + 1, &end, 10);
        when = (uint32_t)strtoul(end + 1, NULL, 10);
        if (when > 86400000u) { /* the reference is never older than a day: the same message, a second after it */
            when = 1000;
            memcpy(want + 10, "e8030000", 8);
        }
    }
    then = smp != NULL ? at + 2000 + when - when % 2000 : at + (plain ? c->rates.screen_alive : c->rates.screen_every);
    f0.uptime_s -= (uint32_t)(then / 1000 - at / 1000); /* the same second it started */
    memset(ring_full, 0, sizeof ring_full);
    CHECK(devui_contract_init(&eng, c, series, (uint16_t)(whole ? number - 1 : plain ? number - 1 : number - 2), 5));
    devui_contract_online(&eng, true, 1700000000000u, at);
    eng.discard = true;
    CHECK(go(at) && m.frame == DEVUI_CONTRACT_FRAME_CONTRACT);
    if (!whole && !none) { /* the state before, whole */
        answer(DEVUI_CONTRACT_UNKNOWN, 1, at);
        eng.discard = true;
        devui_contract_publish(&eng, old_state, at);
        CHECK(go(at) && m.state);
    } else {
        devui_contract_publish(&eng, old_state, at);
    }
    eng.app_back = eng.app_open = false;
    if (smp != NULL) {
        eng.first = eng.sent_top = sn - 1; /* one that waits for its answer, for the last number not to end the series */
        eng.unsent = eng.next = sn;
        at = then;
        eng.ref_at = at - when;
        eng.sample_due = at;
        eng.screen_due = at;
        eng.screen_at = eng.whole_at = (uint32_t)(at - 2000);
    } else {
        at = then;
        eng.sample_due = at + 1;
    }
    answer(DEVUI_CONTRACT_OK, none ? 0 : 1, at);
    eng.app_back = false;
    eng.answer_at = (uint32_t)at;
    if (smp != NULL) {
        eng.rates.send_time = eng.rates.send_samples = 0;
        eng.unsent = eng.next;
        eng.restart = false;
    }
    if (key(write, "alive")) eng.rates.screen_alive = (uint32_t)number_of(write, "alive");
    devui_contract_publish(&eng, now_state, at);
    CHECK(next(at));
    CHECK(m.frame == DEVUI_CONTRACT_FRAME_PUBLISH && m.to == CLOUD && !m.block && m.state == whole);
    CHECK(is(msg, m.len, want));
    if (!none) {
        CHECK(is(msg, devui_contract_for_screens(c, msg, m.len), tabs));
    }
    free(want);
    if (devui_test_failures != before) {
        fprintf(stderr, "  in the message \"%s\"\n", name);
    }
}

static void vectors(const char *path)
{
    static char line[70000], name[256], cn[64], state[9000], write[512], bytes[9000];
    int messages = 0;
    char kind = 0;
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        perror(path);
        exit(2);
    }
    while (fgets(line, sizeof line, f) != NULL) {
        line[strcspn(line, "\r\n")] = 0;
        if (strncmp(line, "contract ", 9) == 0 || strncmp(line, "message ", 8) == 0) {
            kind = line[0];
            snprintf(name, sizeof name, "%.255s", strchr(line, ' ') + 1);
        } else if (strcmp(line, "end") == 0) {
            kind = 0;
        } else if (kind == 'c' && (strncmp(line, "  hash ", 7) == 0 || strncmp(line, "  sample ", 9) == 0)) {
            devui_contract_t *c = strcmp(name, "full") == 0 ? &full : strcmp(name, "private") == 0 ? &private_ : strcmp(name, "types") == 0 ? &types : NULL;
            if (c == NULL) {
                continue; /* the others are the generator's */
            }
            if (line[2] == 'h') {
                CHECK(hex(line + 7, c->hash, 32) == 32);
            } else {
                CHECK(atoi(line + 9) == c->sample_max);
            }
        } else if (kind == 'm' && strncmp(line, "  contract ", 11) == 0) {
            snprintf(cn, sizeof cn, "%.63s", line + 11);
        } else if (kind == 'm' && strncmp(line, "  state ", 8) == 0) {
            snprintf(state, sizeof state, "%.8999s", line + 8);
        } else if (kind == 'm' && strncmp(line, "  write ", 8) == 0) {
            snprintf(write, sizeof write, "%.511s", line + 8);
        } else if (kind == 'm' && strncmp(line, "  bytes ", 8) == 0) {
            snprintf(bytes, sizeof bytes, "%.8999s", line + 8);
        } else if (kind == 'm' && strncmp(line, "  tabs ", 7) == 0) {
            vector(name, cn, state, write, bytes, line + 7);
            messages++;
        }
    }
    fclose(f);
    printf("%d messages of contrato-1.vec\n", messages);
    CHECK(messages == 12);
}

/* ---- the screen, rule by rule ---------------------------------------------------------------------------------------- */

static full_t reading(void)
{
    full_t s;
    memset(&s, 0, sizeof s);
    s.temperature = 25;
    s.wifi_rssi = -60;
    s.ip[0] = 10;
    memcpy(s.note, "ok", 3);
    return s;
}

static bool put(const full_t *s, uint64_t now)
{
    full_t x = *s;
    x.uptime_s = (uint32_t)(now / 1000u);
    return devui_contract_publish(&eng, &x, now);
}

#define MARKS(x) (msg[0] == (0xD0u | (x)))

static void screen(void)
{
    full_t s = reading();
    uint64_t t = 5000;
    CHECK(devui_contract_init(&eng, &full, 9, 100, 1));
    CHECK(!next(t));
    devui_contract_online(&eng, false, 0, t);
    devui_contract_page(&eng, CLOUD, true);
    CHECK(!next(t)); /* nothing published yet */
    CHECK(put(&s, t));
    CHECK(next(t) && m.frame == DEVUI_CONTRACT_FRAME_DATA && m.state && m.to == CLOUD && MARKS(5) && msg[3] == 101);
    devui_contract_sent(&eng, 0, t); /* the queue refused */
    CHECK(!next(t + 999));
    CHECK(next(t + 1000) && MARKS(5) && msg[3] == 101);
    devui_contract_sent(&eng, 0, t + 1000);
    devui_contract_ready(&eng, CLOUD);
    CHECK(go(t + 1001) && MARKS(5) && msg[3] == 101 && !go(t + 1001));

    /* the grid is the first publish's: 5000 + 2 s */
    t = 9000;
    s.temperature = 25.09f; /* below the tolerance */
    put(&s, t);
    CHECK(!go(t));
    t = 11000;
    s.temperature = 25.11f; /* the drift is from the value sent */
    put(&s, t - 500);
    CHECK(!go(t - 1));
    CHECK(next(t) && MARKS(1) && m.len == 8 && msg[3] == 102 && msg[5] == 1 && !m.state);
    devui_contract_sent(&eng, 0, t); /* refused: it goes again, with the same reading */
    put(&s, t + 1500);
    CHECK(go(t + 1500) && MARKS(1) && m.len == 8 && msg[3] == 102);
    CHECK(!go(t + 1501));

    /* urgent: whole, at once, at most one each 300 ms */
    t = 15100;
    s.heat.relay = true;
    put(&s, t);
    CHECK(go(t) && MARKS(5) && m.state && msg[3] == 103);
    s.heat.relay = false;
    put(&s, t + 100);
    CHECK(!go(t + 299));
    CHECK(go(t + 300) && MARKS(5) && msg[3] == 104);

    /* a firmware that stopped: not even "nothing changed" */
    for (t = 15500; t < 80000; t += 100) {
        CHECK(!go(t));
    }
    put(&s, t);
    CHECK(go(t + 1000) && MARKS(5)); /* the whole of each minute, late */
    const uint64_t whole = t + 1000;
    uint64_t last = whole;
    int same = 0;
    for (t = whole + 10; t < whole + 58000; t += 10) {
        put(&s, t);
        if (go(t)) {
            CHECK(MARKS(1) && m.len == 5 && msg[3] == 105);
            CHECK(t - last <= 30000 + 250 && t - last > 26000);
            last = t;
            same++;
        }
    }
    CHECK(same == 2 || same == 1);
    for (; t < whole + 62000 && !go(t); t += 10) {
        put(&s, t);
    }
    CHECK(MARKS(5) && t <= whole + 60000 + 250);

    /* asked: at most one a second */
    put(&s, t);
    devui_contract_want(&eng, CLOUD);
    CHECK(!next(t + 999) || !m.state);
    CHECK(go(t + 1000) && m.state && !go(t + 1000));

    /* another page 100 ms before the instant: what changed since waits for the next one */
    t = 5000 + ((t + 1000 - 5000) / 2000 + 2) * 2000;
    put(&s, t - 100);
    devui_contract_page(&eng, CLOUD, true);
    CHECK(go(t - 100) && m.state);
    s.wifi_rssi = -64; /* 4 dBm: the tolerance itself is a change, 3 are not */
    put(&s, t);
    CHECK(!go(t));
    put(&s, t + 2000);
    CHECK(go(t + 2000) && MARKS(1) && m.len == 7 && (int8_t)msg[6] == -64);
    s.wifi_rssi = -61;
    put(&s, t + 4000);
    CHECK(!go(t + 4000));
    devui_contract_page(&eng, CLOUD, false);
    t += 4000;

    /* the last page closed: nothing more */
    devui_contract_page(&eng, CLOUD, false);
    s.heat.relay = true;
    s.temperature = 3;
    for (uint64_t u = t + 1100; u < t + 200000; u += 500) {
        put(&s, u);
        CHECK(!go(u));
    }
}

/* What passes by itself is not a change, however the seconds of the two clocks fall. */
static void counts_at(uint32_t phase)
{
    full_t s = reading();
    int changes = 0;
    CHECK(devui_contract_init(&eng, &full, 9, 0, 1));
    devui_contract_online(&eng, false, 0, 700);
    devui_contract_page(&eng, CLOUD, true);
    for (uint64_t t = 700; t < 200000; t += 130) {
        const uint64_t u = t + phase; /* the firmware's own second */
        s.heat.wait_s = (uint16_t)(u < 60000 ? 60 - u / 1000 : u >= 100000 && u < 140000 ? 140 - u / 1000 : 0);
        s.uptime_s = (uint32_t)(u / 1000);
        devui_contract_publish(&eng, &s, t);
        if (go(t) && MARKS(1) && m.len > 5) {
            changes++;
            CHECK(m.len == 8 && msg[5] == 1u << 3 && (msg[6] == 40 || msg[6] == 39 || msg[6] == 38) && t > 99000 && t < 103000);
        }
    }
    CHECK(changes == 1); /* only the second countdown starting */
    s.uptime_s = 3;
    devui_contract_publish(&eng, &s, 201000);
    while (!go(201000)) {
        CHECK(eng.screen_due < 204000);
        eng.screen_due = 201000;
    }
    CHECK(MARKS(1) && msg[5] == 1u << 4 && msg[6] == 3);
}

static void counts(void)
{
    for (uint32_t phase = 0; phase < 1000; phase += 50) {
        counts_at(phase);
    }
}

/* The modes, who is watching, the hidden page and the board's own pages. */
static void audiences(void)
{
    full_t s = reading();
    uint64_t t = 1000;
    CHECK(devui_contract_init(&eng, &full, 9, 0, 1));
    put(&s, t); /* sample 1, with no connection */
    devui_contract_online(&eng, true, 1700000000000u, t + 10);
    CHECK(next(t + 10) && m.frame == DEVUI_CONTRACT_FRAME_CONTRACT);
    {
        devui_tlv_iter_t it;
        devui_tlv_t v;
        devui_tlv_iter_init(&it, msg, m.len);
        CHECK(devui_tlv_next(&it, &v) == DEVUI_TLV_OK && v.type == 0x85 && v.len == 34 + 10 && v.value[0] == 2 && v.value[2] == full.hash[0]);
        CHECK(devui_tlv_next(&it, &v) == DEVUI_TLV_OK && v.type == 0x86 && v.len == 20 && devui_get_u32(v.value) == 9 &&
              devui_get_u32(v.value + 4) == 2 && devui_get_u32(v.value + 8) == 1 && devui_get_u64(v.value + 12) == 1700000000000u);
        CHECK(devui_tlv_next(&it, &v) == DEVUI_TLV_OK && v.type == 0x87 && v.len == 8 && devui_get_u16(v.value) == 3 &&
              devui_get_u32(v.value + 2) == 2048 && devui_get_u16(v.value + 6) == 2048);
        CHECK(devui_tlv_next(&it, &v) == DEVUI_TLV_END);
    }
    devui_contract_sent(&eng, CLOUD, t + 10);
    CHECK(!go(t + 20)); /* no answer yet: the samples wait, and nobody has a page */
    devui_contract_page(&eng, CLOUD, true);
    CHECK(go(t + 30) && m.frame == DEVUI_CONTRACT_FRAME_PUBLISH && MARKS(5)); /* the page that opened, hidden or not */
    answer(DEVUI_CONTRACT_OK, 0, t + 40);
    /* the sample of before the connection: a block, and "restart"; 10 ms before the reference */
    CHECK(go(t + 50) && m.block && m.to == CLOUD && MARKS(0xB) && devui_get_u32(msg + 1) == 9 && devui_get_u32(msg + 5) == 1 &&
          devui_get_u32(msg + 9) == 1 && devui_get_u16(msg + 13) == 2 && devui_get_u32(msg + 15) == (uint32_t)(1700000000000u - 10) &&
          devui_get_u32(msg + 21) == 120000 && devui_get_u16(msg + 25) == 1 && m.len == 27 + 3);
    CHECK(!go(t + 60));

    /* hidden: only what is urgent */
    for (t = 2000; t < 100000; t += 1000) {
        s.temperature += 1;
        put(&s, t);
        CHECK(!go(t));
    }
    s.heat.state = 1;
    put(&s, t);
    CHECK(go(t) && MARKS(5) && m.to == CLOUD);
    /* the sample with nobody watching: alone */
    put(&s, 121000);
    CHECK(go(121000) && MARKS(2) && m.len == 14 && devui_get_u32(msg + 1) == 2 && !go(121000));
    /* somebody looks: whole, then as ever */
    answer(DEVUI_CONTRACT_OK, 1, 122000);
    CHECK(go(122000) && MARKS(5));

    /* the board's own page: whole for all; then both */
    devui_contract_page(&eng, LOCAL, true);
    CHECK(go(122500) && MARKS(5) && m.to == (CLOUD | LOCAL));
    s.temperature = 1;
    put(&s, 125000);
    CHECK(go(125000) && MARKS(1) && m.to == (CLOUD | LOCAL));
    /* the cloud's queue is full: the board's page goes on, and the cloud gets a whole one when it can */
    s.temperature = 2;
    put(&s, 127000);
    CHECK(devui_contract_next(&eng, msg, sizeof msg, 3, 3, true, 127000, &m) == false || m.to == LOCAL);
    devui_contract_sent(&eng, LOCAL, 127000);
    s.temperature = 3;
    put(&s, 129000);
    CHECK(devui_contract_next(&eng, msg, sizeof msg, 3, 3, true, 129000, &m) && m.to == LOCAL);
    devui_contract_sent(&eng, LOCAL, 129000);
    CHECK(go(129500) && MARKS(5) && (m.to & CLOUD) != 0);
    /* and one that only the cloud refused is a whole one for it, and no more for the page */
    s.temperature = 4;
    put(&s, 131000);
    CHECK(next(131000) && m.to == (CLOUD | LOCAL));
    devui_contract_sent(&eng, LOCAL, 131000);
    s.temperature = 5;
    put(&s, 131900);
    CHECK(!go(131900));
    CHECK(go(132100) && MARKS(5));

    /* nobody watching in the cloud: the page here costs it nothing, and its sample goes alone */
    answer(DEVUI_CONTRACT_OK, 0, 133000);
    devui_contract_ack(&eng, 0, status().series, status().first, status().next - 1, 0, 133000);
    int up = 0, here = 0;
    for (t = 133010; t < 300000; t += 100) {
        s.temperature = (float)(t / 1000 % 7);
        put(&s, t);
        while (go(t)) {
            up += (m.to & CLOUD) != 0;
            here += (m.to & LOCAL) != 0;
            CHECK((m.to & CLOUD) == 0 || MARKS(2));
        }
    }
    CHECK(up == 1 && here > 70);
    /* offline: the same page goes on */
    devui_contract_offline(&eng);
    here = 0;
    for (; t < 310000; t += 100) {
        s.temperature = (float)(t / 1000 % 7);
        put(&s, t);
        while (go(t)) {
            here++;
            CHECK(m.to == LOCAL);
        }
    }
    CHECK(here >= 4);

    /* "off": by DATA, and the samples wait; a result of the future is as off */
    connect_ok(0, 1700000400000u, t);
    answer(77, 1, t);
    CHECK(status().mode == DEVUI_CONTRACT_MODE_DATA);
    devui_contract_page(&eng, CLOUD, true);
    CHECK(go(t + 400) && m.frame == DEVUI_CONTRACT_FRAME_DATA && MARKS(5));
    const uint32_t kept = status().next - status().first;
    CHECK(kept >= 1);
    /* with no product they are thrown away, and no more are made */
    answer(DEVUI_CONTRACT_NO_PRODUCT, 1, t + 500);
    CHECK(!status().pending && status().mode == DEVUI_CONTRACT_MODE_SCREEN);
    CHECK(!put(&s, t + 500000) && !status().pending);
}

static void idle(void)
{
    static private_t s;
    int whole = 0;
    static uint32_t ring[1024];
    devui_contract_t c = private_;
    c.history_app = false;
    c.history = ring;
    c.history_size = 4096;
    c.rates.history_every = 60000;
    c.rates.screen_every = 4000;
    c.rates.send_samples = 0;
    c.rates.send_time = 0;
    CHECK(devui_contract_init(&eng, &c, 9, 0, 1));
    connect_ok(0, 1700000000000u, 0);
    for (uint64_t t = 0; t <= 1500000; t += 50) {
        devui_contract_publish(&eng, &s, t);
        while (go(t)) {
            if (m.state) {
                CHECK(t % 300000 == 0);
                whole++;
            } else {
                CHECK(MARKS(2));
            }
            devui_contract_ack(&eng, 0, 9, status().first, status().next - 1, 0, t);
        }
    }
    CHECK(whole == 6);
    CHECK(!go(1900000)); /* a firmware that stopped */

    /* a null is one, whatever its bits; and a page that is hidden gets what the queue refused */
    connect_ok(0, 1700000000000u, 2000000);
    devui_contract_page(&eng, CLOUD, true);
    uint32_t bits = 0xFFC12345u;
    memcpy(&s.power, &bits, 4);
    devui_contract_publish(&eng, &s, 2000000);
    CHECK(next(2000000) && m.state);
    devui_contract_sent(&eng, 0, 2000000);
    CHECK(next(2001000) && m.state && devui_get_u32(msg + devui_contract_for_screens(&c, msg, m.len) - 8) == 0x7FC00000u);
    devui_contract_sent(&eng, 0, 2001000);
    /* the same when the board's own page took it */
    devui_contract_page(&eng, LOCAL, true);
    CHECK(next(2002000) && m.to == (CLOUD | LOCAL));
    devui_contract_sent(&eng, LOCAL, 2002000);
    CHECK(go(2003000) && m.state && (m.to & CLOUD) != 0);
}

/* The rules of the remote adjustment: all of the set or nothing. */
static void rates(void)
{
    devui_contract_rates_t r = full.rates;
    devui_contract_down_t d;
    CHECK(devui_contract_rates_ok(&full, &r));
#define BAD(field, value)                          \
    do {                                           \
        r = full.rates;                            \
        r.field = (value);                         \
        CHECK(!devui_contract_rates_ok(&full, &r)); \
    } while (0)
    BAD(screen_every, 100);
    BAD(screen_every, 7000);
    BAD(screen_alive, 4000);
    BAD(screen_alive, 1000);
    BAD(screen_whole, 9000);
    BAD(screen_idle, 9000);
    BAD(screen_idle, 86400001);
    BAD(history_every, 0);
    BAD(history_every, 500);
    BAD(history_every, 86402000);
    BAD(send_time, 60000);
    BAD(send_samples, 1);
    BAD(send_samples, 400); /* 2 x 400 x 3 B + 64 > 2048 */
    BAD(send_bytes, 31);
    BAD(send_bytes, 4001);
    BAD(send_bytes, 1000);
    BAD(history_live, 2);
    r = full.rates;
    r.send_samples = 330;
    CHECK(devui_contract_rates_ok(&full, &r)); /* 1980 + 64 */
    r.send_samples = 331;
    CHECK(!devui_contract_rates_ok(&full, &r));
    r.screen_every = r.history_every = 1000;
    r.send_samples = 0;
    CHECK(devui_contract_rates_ok(&full, &r));
    CHECK(devui_contract_rates_ok(&types, &types.rates));
    {
        devui_contract_t small = full;
        small.history_size = 423; /* two minutes at one a second: 120 x 3 B + 64 */
        CHECK(!devui_contract_rates_ok(&small, &r));
        small.history_size = 424;
        CHECK(devui_contract_rates_ok(&small, &r));
        /* from 2 s to 3 s: the next sample is within the slack of the old period, and still another segment */
        full_t x = reading();
        small = full;
        small.rates.screen_every = 1000;
        small.rates.history_every = 2000;
        CHECK(devui_contract_init(&eng, &small, 9, 0, 1));
        put(&x, 0);
        connect_ok(0, 1700000000000u, 100);
        memset(&d, 0, sizeof d);
        d.has_rates = true;
        d.rates = small.rates;
        d.rates.history_every = 3000;
        CHECK(devui_contract_received(&eng, &d, 200));
        CHECK(!put(&x, 2999) && put(&x, 3000));
        CHECK(go(3000) && m.block && devui_get_u16(msg + 25) == 1 && devui_get_u32(msg + 21) == 2000);
    }

    full_t s = reading();
    CHECK(devui_contract_init(&eng, &full, 9, 0, 1));
    connect_ok(1, 1700000000000u, 0);
    put(&s, 0);
    CHECK(go(0) && MARKS(7));
    memset(&d, 0, sizeof d);
    d.has_rates = d.has_watch = true;
    d.watch = 1;
    d.rates = full.rates;
    d.rates.screen_every = 7000;
    CHECK(!devui_contract_received(&eng, &d, 500) && eng.rates.screen_every == 2000 && eng.rates.history_every == 120000);
    d.rates.screen_every = 4000;
    d.rates.screen_alive = 45000;
    d.rates.history_every = 8000;
    CHECK(devui_contract_received(&eng, &d, 700));
    CHECK(go(700) && MARKS(5) && devui_get_u16(msg + 13) == 45); /* the pages learn the new `alive` */
    CHECK(!put(&s, 7999) && put(&s, 8003)); /* from the last instant, on one grid */
    s.temperature = 7;
    CHECK(go(8003) && MARKS(3));
    CHECK(!go(8010));
    /* a new period is another segment: another block */
    devui_contract_offline(&eng);
    connect_ok(0, 1700000000000u + 9000, 9000);
    CHECK(go(9000) && m.block && devui_get_u32(msg + 21) == 120000 && devui_get_u16(msg + 25) == 1 && MARKS(0xB));
    CHECK(go(9000) && m.block && devui_get_u32(msg + 21) == 8000 && devui_get_u16(msg + 25) == 1 && MARKS(0xA));
    CHECK(!go(9000));
}

/* New rates on a board that published before its clock reached one `every`: the grid never goes back past its start. */
static void rates_early(void)
{
    static types_t s;
    devui_contract_t c = types;
    devui_contract_down_t d;
    int changed = 0;
    c.rates.screen_every = 2000;
    memset(&s, 0, sizeof s);
    memset(&d, 0, sizeof d);
    CHECK(devui_contract_init(&eng, &c, 1, 0, 1));
    devui_contract_publish(&eng, &s, 300);
    devui_contract_online(&eng, true, 1700000000000u, 400);
    CHECK(go(400) && m.frame == DEVUI_CONTRACT_FRAME_CONTRACT);
    d.has_result = d.has_rates = d.has_watch = true;
    d.watch = 1;
    d.rates = c.rates;
    d.rates.screen_alive = 20000;
    CHECK(devui_contract_received(&eng, &d, 500));
    CHECK(eng.screen_due == 2300);
    d.has_result = false;
    d.rates.screen_every = 5000; /* and once more, before any instant was used */
    CHECK(devui_contract_received(&eng, &d, 600));
    CHECK(eng.screen_due == 5300);
    d.rates.screen_every = 2000;
    CHECK(devui_contract_received(&eng, &d, 700));
    CHECK(eng.screen_due == 2300);
    for (uint64_t t = 700; t < 60000; t += 100) {
        s.u8++;
        devui_contract_publish(&eng, &s, t);
        changed += go(t) && MARKS(1);
    }
    CHECK(changed >= 25);
}

/* ---- the history, rule by rule --------------------------------------------------------------------------------------- */

static void samples(void)
{
    full_t s = reading();
    devui_contract_t c = full;
    uint64_t t;
    c.rates.history_every = 2000;
    CHECK(devui_contract_init(&eng, &c, 9, 0, 1));
    connect_ok(1, 1700000000000u, 0);
    /* one message for both, always, however the two tasks fall */
    int n = 0;
    for (t = 0; t < 60000; t += 7) {
        if (next(t)) {
            n++;
            CHECK(t < 58000 ? (msg[0] & 3u) == 3u : true);
            devui_contract_sent(&eng, m.to, t);
        }
        if (t / 7 % 13 == 5) {
            s.temperature += 0.2f;
            put(&s, t);
        }
    }
    CHECK(n == 30);
    /* the instants with no publish() are a gap */
    const uint32_t before = status().next;
    CHECK(put(&s, 90500) && !put(&s, 91900) && put(&s, 92040) && status().next == before + 2);

    /* a sample's time in a block is within the slack, and a gap is another block */
    devui_contract_offline(&eng);
    connect_ok(0, 1700000100000u, 100000);
    CHECK(go(100000) && m.block && MARKS(0xB) && devui_get_u16(msg + 25) == before - 1);
    CHECK(go(100000) && m.block && MARKS(0xA) && devui_get_u16(msg + 25) == 2 && devui_get_u32(msg + 15) == (uint32_t)(1700000090500u) &&
          !go(100000));
    const uint32_t next_ = status().next;
    /* the cloud confirms: only up to what went, only of its series */
    CHECK(!devui_contract_ack(&eng, 0, 8, 1, 5, 0, 100001) && status().first == 1);
    devui_contract_ack(&eng, 0, 9, 1, 5, 0, 100001);
    CHECK(status().first == 6 && status().unsent == next_);
    devui_contract_ack(&eng, 0, 9, 1, 3, 0, 100001);
    CHECK(status().first == 6);
    /* a retry: nothing until its time, then a restart from the oldest */
    devui_contract_ack(&eng, 1, 9, 6, 8, 5000, 100002);
    CHECK(status().unsent == 6 && !go(105001));
    put(&s, 105001);
    CHECK(go(105002) && m.block && MARKS(0xB) && devui_get_u32(msg + 5) == 6);
    while (go(105002)) {
        CHECK(MARKS(0xA) || (MARKS(2) && devui_get_u32(msg + 1) == status().next - 1)); /* the newest may go loose */
    }
    /* the quota: until the next CONTRACT down */
    devui_contract_ack(&eng, 2, 9, 6, 8, 0, 105003);
    CHECK(!go(300000));
    answer(DEVUI_CONTRACT_OK, 0, 300000);
    CHECK(go(300001) && MARKS(0xB) && devui_get_u32(msg + 5) == 6);
    while (go(300001)) {
    }
    devui_contract_ack(&eng, 2, 9, 6, 8, 0, 400000);
    CHECK(!go(999999) && go(1000000) && MARKS(0xB)); /* or 10 min */
    while (go(1000000)) {
    }
    /* refused and of another owner: out, and counted */
    devui_contract_ack(&eng, 4, 9, 6, 7, 0, 1000001);
    devui_contract_ack(&eng, 3, 9, 8, 8, 0, 1000001);
    CHECK(status().first == 9 && status().refused == 3);
    /* one that skips what is still here frees nothing: everything goes again */
    devui_contract_ack(&eng, 0, 9, 12, 14, 0, 1000002);
    CHECK(status().first == 9 && status().unsent == 9);
    CHECK(go(1010002) && MARKS(0xB) && devui_get_u32(msg + 5) == 9);
    while (go(1010002)) {
    }
    devui_contract_ack(&eng, 0, 9, 9, status().next + 50, 0, 1010003);
    CHECK(!status().pending);

    /* another owner: empty, another series, and the CONTRACT before anything */
    put(&s, 1012000);
    CHECK(status().pending);
    devui_contract_owner(&eng, 1, 55);
    CHECK(status().pending && status().series == 9);
    devui_contract_owner(&eng, 2, 55);
    CHECK(!status().pending && status().series == 55 && status().next == 1);
    CHECK(eng.sync == 0); /* and whoever watches learns the series from a whole state */
    CHECK(put(&s, 1014000));
    CHECK(go(1014000) && m.frame == DEVUI_CONTRACT_FRAME_CONTRACT);
    CHECK(go(1014000) && MARKS(2) && devui_get_u32(msg + 1) == 1);

    /* each day the reference again */
    bool again = false;
    for (t = 1015000; t < 1014000u + 86400000u + 5000u; t += 1000) {
        put(&s, t);
        while (go(t)) {
            again = again || m.frame == DEVUI_CONTRACT_FRAME_CONTRACT;
            CHECK(!again || t >= 1014000u + 86400000u);
        }
        devui_contract_ack(&eng, 0, 55, status().first, status().next, 0, t);
    }
    CHECK(again);
}

/* The answer that never comes (an ERROR 4429 nobody knew as the contract's): 3 min after the last sign of the cloud
 * everything goes again, with a restart. A cloud that is only slow is never asked twice. */
static void unanswered(void)
{
    static uint8_t all[256];
    static private_t p;
    full_t s = reading();
    devui_contract_t c = full, a = private_;
    devui_contract_ask_t ask;
    uint32_t len, used;
    uint64_t t;
    c.rates.history_every = 2000;
    CHECK(devui_contract_init(&eng, &c, 9, 0, 1));
    connect_ok(0, 1700000000000u, 0);
    CHECK(put(&s, 0) && go(0) && MARKS(2));
    CHECK(!go(179999) && status().unsent == 2);
    CHECK(go(180000) && m.block && MARKS(0xB) && devui_get_u32(msg + 5) == 1 && !go(180000));
    /* and again: the time counts from the new order */
    CHECK(!go(359999) && go(360000) && MARKS(0xB) && devui_get_u32(msg + 5) == 1);
    devui_contract_ack(&eng, 0, 9, 1, 1, 0, 360001);
    CHECK(!status().pending && !go(900000)); /* nothing waits: no time counts */
    /* the time starts at the first one with no answer, not at the last one that went */
    for (t = 900000; t < 1080000; t += 2000) {
        CHECK(put(&s, t) && go(t) && MARKS(2));
    }
    CHECK(go(1080000) && MARKS(0xB) && devui_get_u32(msg + 5) == 2 && devui_get_u16(msg + 25) == 90);
    /* a slow cloud: each answer, of whatever it is, is a sign of it */
    for (int i = 0; i < 6; i++) {
        t += 170000;
        CHECK(!go(t));
        devui_contract_ack(&eng, 0, 9, status().first, status().first + 9, 0, t);
        CHECK(status().pending);
    }
    CHECK(!go(t + 179999));
    /* what the cloud asked to wait for waits: `quota` for its 10 min, `retry` for its time */
    devui_contract_ack(&eng, 2, 9, status().first, status().first, 0, t);
    CHECK(!go(t + 599999) && go(t + 600000) && MARKS(0xB) && !go(t + 600000));
    t += 600000;
    devui_contract_ack(&eng, 1, 9, status().first, status().first, 400000, t);
    CHECK(!go(t + 399999) && go(t + 400000) && MARKS(0xB) && !go(t + 400000 + 179999));
    /* with the history off no answer is waited for */
    t += 400000;
    answer(DEVUI_CONTRACT_OFF, 0, t);
    CHECK(!go(t + 200000) && status().unsent == status().next);

    /* with buffer "app": it is asked again from the oldest */
    a.rates.history_every = 4000;
    a.rates.send_time = a.rates.send_samples = 0;
    a.rates.screen_idle = 0;
    CHECK(devui_contract_init(&eng, &a, 77, 0, 4));
    connect_ok(0, 1700000000000u, 0);
    CHECK(devui_contract_ask(&eng, 4000, 2000, 0, &ask));
    CHECK(devui_contract_give(&eng, ask.id, all, 0, msg, sizeof msg, 4000, 2000, 0, &m, &used) == DEVUI_CONTRACT_GIVE_END);
    CHECK(devui_contract_publish(&eng, &p, 0) && go(0) && MARKS(2));
    memcpy(all, devui_contract_record(&eng, &len), 64);
    CHECK(!go(179999) && !devui_contract_ask(&eng, 4000, 2000, 179999, &ask));
    CHECK(!go(180000) && devui_contract_ask(&eng, 4000, 2000, 180000, &ask) && ask.series == 0);
    /* a slow card is no fault of the cloud's: nothing waits for an answer until something goes */
    CHECK(!go(400000));
    CHECK(devui_contract_give(&eng, ask.id, all, len, msg, sizeof msg, 4000, 2000, 400000, &m, &used) == DEVUI_CONTRACT_GIVE_BUILT);
    CHECK(MARKS(0xB) && devui_get_u32(msg + 5) == 1);
    devui_contract_sent(&eng, CLOUD, 400000);
    CHECK(!go(579999) && !devui_contract_ask(&eng, 4000, 2000, 579999, &ask));
    CHECK(devui_contract_ack(&eng, 0, 77, 1, 1, 0, 579999) && !go(800000) && !devui_contract_ask(&eng, 4000, 2000, 800000, &ask));
}

/* The numbers of a series run out: another one. */
static void wrap(void)
{
    full_t s = reading();
    devui_contract_t c = full;
    c.rates.history_every = 2000;
    CHECK(devui_contract_init(&eng, &c, 9, 0, 1));
    connect_ok(0, 1700000000000u, 0);
    put(&s, 0);
    CHECK(go(0));
    eng.first = 0xFFFFFFFDu;
    eng.sent_top = eng.unsent = eng.next = 0xFFFFFFFEu;
    put(&s, 2000);
    put(&s, 4000);
    CHECK(status().next == 0 && status().next - status().unsent == 2);
    CHECK(go(4000) && m.block && MARKS(0xB) && devui_get_u32(msg + 5) == 0xFFFFFFFDu && devui_get_u16(msg + 25) == 3);
    CHECK(!go(4000) && status().series == 9);
    devui_contract_ack(&eng, 0, 9, 0xFFFFFFFDu, 0xFFFFFFFEu, 0, 4001);
    CHECK(status().first == 0xFFFFFFFFu && status().pending);
    put(&s, 6000);
    CHECK(status().series != 9 && status().series != 0 && status().next == 2 && status().dropped == 1);
    CHECK(go(6000) && m.frame == DEVUI_CONTRACT_FRAME_CONTRACT && go(6000) && devui_get_u32(msg + 1) == 1);
    /* near the end, with nothing waiting: before it, and nothing is lost */
    devui_contract_ack(&eng, 0, status().series, 1, 1, 0, 6001);
    eng.first = eng.unsent = eng.sent_top = eng.next = 0xFFFF0001u;
    const uint32_t old = status().series;
    put(&s, 8000);
    CHECK(status().series != old && status().next == 2 && status().dropped == 1);
}

static uint32_t drain_blocks(uint64_t now)
{
    uint32_t n = 0;
    while (go(now)) {
        CHECK(m.block);
        n += devui_get_u16(msg + 25);
    }
    return n;
}

static void packets(void)
{
    full_t s = reading();
    devui_contract_t c = full;
    c.rates.history_every = 2000;
    for (int kind = 0; kind < 4; kind++) {
        /* 30 samples by time, 20 by samples, 40 by bytes, and half of a memory of 512 B before 5 min of a packet */
        static const uint32_t want[] = {31, 20, 40, 82};
        c.rates.send_time = kind == 0 ? 61000 : kind == 3 ? 180000 : 0;
        c.rates.send_samples = kind == 1 ? 20 : 0;
        c.rates.send_bytes = kind == 2 ? 120 : 0;
        c.history_size = 2048;
        CHECK(devui_contract_init(&eng, &c, 9, 0, 1));
        if (kind == 3) {
            c.history_size = 512; /* smaller than the rules let it be, only for this */
        }
        connect_ok(0, 1700000000000u, 0);
        uint32_t made = 0;
        for (uint64_t t = 0; t < 600000; t += 500) {
            made += put(&s, t);
            const uint32_t n = drain_blocks(t);
            if (n != 0) {
                CHECK(kind == 0 ? n == 30 || n == 31 : n == want[kind]);
                CHECK(n == made);
                made = 0;
                devui_contract_ack(&eng, 0, 9, 1, status().next, 0, t);
            }
        }
        /* somebody watching: at once, one by one, with the screen */
        answer(DEVUI_CONTRACT_OK, 1, 600000);
        CHECK(go(600000) && m.state);
        drain_blocks(600000);
        CHECK(status().unsent == status().next);
        put(&s, 602000);
        CHECK(go(602000) && MARKS(3));
        /* and not with `live` off */
        eng.rates.history_live = 0;
        put(&s, 604000);
        CHECK(!go(604000) || (msg[0] & 2u) == 0);
        /* a packet in more than one block goes whole */
        if (kind == 2) {
            eng.rates.history_live = 1;
            CHECK(go(604000) && MARKS(3));
            devui_contract_ack(&eng, 0, 9, 1, status().next, 0, 604000);
            answer(DEVUI_CONTRACT_OK, 0, 604000);
            for (uint64_t t = 606000; t < 606000 + 39 * 2000; t += 2000) {
                put(&s, t);
                CHECK(!go(t));
            }
            put(&s, 606000 + 39 * 2000);
            int blocks = 0;
            while (devui_contract_next(&eng, msg, sizeof msg, 200, 60, true, 606000 + 39 * 2000, &m)) {
                CHECK(m.block && m.len <= 60);
                devui_contract_sent(&eng, CLOUD, 606000 + 39 * 2000);
                blocks++;
            }
            CHECK(blocks == 4 && status().unsent == status().next);
        }
        /* a packet by time goes at its time, though the firmware made no more */
        if (kind == 0) {
            CHECK(devui_contract_init(&eng, &c, 9, 0, 1));
            connect_ok(0, 1700000000000u, 0);
            put(&s, 1000);
            put(&s, 3000);
            CHECK(!go(61999) && drain_blocks(62000) == 2);
        }
    }
}

/* Before an update: everything, "confirm now", and it is over when the cloud says so. */
static void flush(void)
{
    full_t s = reading();
    devui_contract_t c = full;
    c.rates.history_every = 2000;
    c.rates.send_time = 60000;
    CHECK(devui_contract_init(&eng, &c, 9, 0, 1));
    connect_ok(0, 1700000000000u, 0);
    CHECK(!devui_contract_flush(&eng));
    for (uint64_t t = 0; t < 20000; t += 1000) {
        put(&s, t);
        CHECK(!go(t));
    }
    CHECK(devui_contract_flush(&eng));
    int n = 0;
    while (devui_contract_next(&eng, msg, sizeof msg, 200, 45, true, 20000, &m)) { /* 6 a block */
        devui_contract_sent(&eng, CLOUD, 20000);
        n++;
        CHECK(MARKS(n == 1 ? 0xB : n == 2 ? 0xE : 0xA) && n <= 2);
    }
    CHECK(n == 2 && status().pending && status().flushing);
    devui_contract_ack(&eng, 0, 9, 1, 10, 0, 20100);
    CHECK(!status().pending && !status().flushing && !go(20100));
    /* it all went, with no answer: only the mark */
    c.rates.send_time = 0;
    CHECK(devui_contract_init(&eng, &c, 9, 0, 1));
    connect_ok(0, 1700000000000u, 0);
    put(&s, 0);
    CHECK(go(0) && MARKS(2));
    CHECK(devui_contract_flush(&eng));
    CHECK(go(1) && m.block && m.len == 27 && MARKS(0xE) && devui_get_u16(msg + 25) == 0 && devui_get_u32(msg + 5) == 2 && !go(1));
    /* the cloud could not: again after its time, and one made meanwhile goes too */
    devui_contract_ack(&eng, 1, 9, 1, 1, 500, 2);
    put(&s, 2000);
    CHECK(go(2000) && MARKS(0xF) && devui_get_u16(msg + 25) == 2 && !go(2000));
    put(&s, 4000);
    CHECK(go(4000) && MARKS(0xE) && devui_get_u16(msg + 25) == 1);
    devui_contract_ack(&eng, 0, 9, 1, 3, 0, 4001);
    CHECK(!status().pending);
}

/* A sample above half the queue goes alone, once there is room; publish() and an answer between next() and sent(). */
static void between(void)
{
    static uint32_t ring[1024];
    static private_t s;
    full_t f = reading();
    devui_contract_t c = private_;
    c.history_app = false;
    c.history = ring;
    c.history_size = 4096;
    c.rates.history_every = 4000;
    c.rates.send_time = c.rates.send_samples = 0;
    s.raw.len = 64;
    CHECK(devui_contract_init(&eng, &c, 9, 0, 1));
    for (uint64_t t = 0; t < 12000; t += 4000) {
        s.raw.data[0] = (uint8_t)t;
        devui_contract_publish(&eng, &s, t);
    }
    connect_ok(0, 0, 12000); /* and the time is not known: 0 */
    CHECK(go(12000) && m.state); /* idle: the first of the connection */
    CHECK(!devui_contract_next(&eng, msg, sizeof msg, 90, 60, true, 12000, &m));
    for (int i = 0; i < 3; i++) {
        CHECK(devui_contract_next(&eng, msg, sizeof msg, 100, 60, true, 12000, &m) && m.block && m.len == 27 + 2 + 71);
        CHECK(devui_get_u16(msg + 25) == 1 && devui_get_u16(msg + 27) == 71 && devui_get_u32(msg + 15) == 0 && devui_get_u16(msg + 19) == 0);
        devui_contract_sent(&eng, CLOUD, 12000);
    }
    CHECK(!go(12000));

    c = full;
    c.rates.history_every = 2000;
    CHECK(devui_contract_init(&eng, &c, 9, 0, 1));
    connect_ok(1, 1700000000000u, 0);
    put(&f, 0);
    CHECK(next(0) && MARKS(7));
    f.temperature = 50;
    put(&f, 2000); /* another state and another sample, before the first message is given for sent */
    devui_contract_sent(&eng, CLOUD, 2000);
    CHECK(status().unsent == 2);
    CHECK(go(2000) && MARKS(3) && (int16_t)devui_get_u16(msg + 11) == 5000);
    put(&f, 4000);
    CHECK(next(4000) && MARKS(3));
    devui_contract_ack(&eng, 1, 9, 1, 1, 500, 4000); /* the cloud asks for all again while one is on its way out */
    devui_contract_sent(&eng, CLOUD, 4000);
    CHECK(status().unsent == 1);
    CHECK(!go(4400) && go(4500) && MARKS(0xB) && devui_get_u32(msg + 5) == 1 && devui_get_u16(msg + 25) == 3);
    put(&f, 6000);
    CHECK(next(6000));
    devui_contract_offline(&eng); /* or the connection falls */
    devui_contract_sent(&eng, CLOUD, 6000);
    CHECK(status().unsent == 1 && eng.sync == 0);

    /* the screen is of the sample it went with, not of a state published since */
    CHECK(devui_contract_init(&eng, &c, 9, 0, 1));
    connect_ok(1, 1700000000000u, 0);
    put(&f, 0);
    CHECK(go(0) && MARKS(7));
    f.temperature = 60;
    put(&f, 2000);
    f.temperature = 70;
    put(&f, 2050);
    CHECK(go(2050) && MARKS(3) && (int16_t)devui_get_u16(msg + 11) == 6000);
    eng.sample_due = 1000000; /* no sample in the next */
    put(&f, 4000);
    CHECK(go(4000) && MARKS(1) && msg[5] == 1 && (int16_t)devui_get_u16(msg + 6) == 7000);
    /* a sample that waits for the screen does not go in a block meanwhile */
    f.heat.relay = !f.heat.relay;
    put(&f, 5900);
    CHECK(go(5900) && MARKS(5));
    f.heat.relay = !f.heat.relay;
    eng.sample_due = 6000;
    put(&f, 6000);
    CHECK(!go(6000) && go(6200) && MARKS(7));

    /* another owner with somebody watching: the CONTRACT, and the new series in a whole state */
    devui_contract_owner(&eng, 2, 56);
    CHECK(go(7000) && m.frame == DEVUI_CONTRACT_FRAME_CONTRACT && go(7000) && MARKS(5) && devui_get_u32(msg + 9) == 56);

    /* only what went is let go, whatever the cloud says */
    c.rates.send_samples = 4;
    CHECK(devui_contract_init(&eng, &c, 9, 0, 1));
    connect_ok(0, 1700000000000u, 0);
    for (uint64_t t = 0; t < 12000; t += 2000) {
        put(&f, t);
        go(t);
    }
    CHECK(status().unsent == 5 && status().next == 7);
    devui_contract_ack(&eng, 0, 9, 1, 6, 0, 12000);
    CHECK(status().first == 5);
    c.rates.send_samples = 0;

    /* made after the CONTRACT went and before its answer: it is waiting, so in a block */
    CHECK(devui_contract_init(&eng, &c, 9, 0, 1));
    devui_contract_online(&eng, true, 1700000000000u, 0);
    CHECK(go(0));
    put(&f, 100);
    CHECK(!go(100));
    answer(DEVUI_CONTRACT_OK, 0, 200);
    CHECK(go(200) && MARKS(0xB));

    /* with no hour there is no reference: a block, with hour 0; it comes, and the CONTRACT goes again */
    CHECK(devui_contract_init(&eng, &c, 9, 0, 1));
    connect_ok(0, 0, 0);
    put(&f, 100);
    CHECK(go(100) && m.block && devui_get_u32(msg + 15) == 0);
    devui_contract_time(&eng, 1700000000000u, 200);
    CHECK(go(200) && m.frame == DEVUI_CONTRACT_FRAME_CONTRACT);
    put(&f, 2100);
    CHECK(go(2100) && MARKS(2) && devui_get_u32(msg + 5) == 1900);
}

/* What the CONTRACT says, and a value the contract does not have. */
static void announce(void)
{
    static const uint8_t head[] = {0x85, 34 + 10, 0, 2, 0};
    const char *longest = "a2345678901234567890123456789012";
    devui_contract_t c = full;
    full_t f = reading();
    CHECK(devui_contract_init(&eng, &c, 9, 0, 1));
    devui_contract_online(&eng, true, 1700000000000u, 0);
    CHECK(next(0) && m.frame == DEVUI_CONTRACT_FRAME_CONTRACT && m.len == 47 + 23 + 11);
    CHECK(memcmp(msg, head, sizeof head) == 0 && memcmp(msg + 5, c.hash, 32) == 0 && memcmp(msg + 37, "thermostat", 10) == 0);
    CHECK(msg[47] == 0x86 && devui_get_u32(msg + 50) == 9 && msg[70] == 0x87 && devui_get_u16(msg + 79) == 2048);
    /* the largest block is the one of a sample that does not fit half the queue */
    devui_contract_sent(&eng, 0, 0);
    devui_contract_ready(&eng, CLOUD);
    CHECK(devui_contract_next(&eng, msg, sizeof msg, 4086, 10, true, 1000, &m) && devui_get_u16(msg + 79) == 27 + 3);
    c.name = longest;
    CHECK(devui_contract_init(&eng, &c, 9, 0, 1));
    devui_contract_online(&eng, true, 1700000000000u, 0);
    CHECK(next(0) && msg[1] == 66 && memcmp(msg + 37, longest, 32) == 0 && msg[69] == 0x86);
    c.name = "";
    CHECK(!devui_contract_init(&eng, &c, 9, 0, 1));
    c.name = "a23456789012345678901234567890123";
    CHECK(!devui_contract_init(&eng, &c, 9, 0, 1));

    CHECK(devui_contract_init(&eng, &full, 9, 0, 1));
    devui_contract_online(&eng, false, 0, 0);
    devui_contract_page(&eng, CLOUD, true);
    f.heat.state = 2;
    put(&f, 1000);
    CHECK(go(1000) && msg[15 + 3] == 2);
    f.heat.state = 3; /* the first one past the end */
    put(&f, 3000);
    CHECK(go(3000) && MARKS(5) && msg[15 + 3] == 0);
}

/* What the connection tells the engine: no blocks now, a message the cloud refused, the owner told late, no history. */
static void connection(void)
{
    full_t f = reading();
    devui_contract_t c = full;
    c.rates.history_every = 2000;
    c.rates.send_samples = 2;
    CHECK(devui_contract_init(&eng, &c, 9, 0, 0));
    put(&f, 0);
    put(&f, 2000);
    devui_contract_adopt(&eng, 7, 10); /* the same owner, known only now */
    CHECK(status().series == 9 && status().first == 1 && status().next == 3);
    connect_ok(0, 1700000000000u, 2000);
    CHECK(!devui_contract_next(&eng, msg, sizeof msg, 4086, 2048, false, 2000, &m)); /* the queue is not empty */
    CHECK(go(2000) && m.block && devui_get_u32(msg + 9) == 7 && devui_get_u16(msg + 25) == 2);

    CHECK(devui_contract_init(&eng, &full, 9, 0, 1));
    eng.none = true;
    connect_ok(1, 1700000000000u, 0);
    put(&f, 0);
    CHECK(go(0) && MARKS(5) && status().next == 1); /* no history: no sample */
    put(&f, 100);
    CHECK(!go(2100));
    devui_contract_lost(&eng, 2100); /* the pages did not get it */
    CHECK(!go(3099) && go(3100) && MARKS(5));
    devui_contract_lost(&eng, 3200);
    CHECK(!devui_contract_received(&eng, &(devui_contract_down_t){0}, 3200) || !go(4199));
    answer(DEVUI_CONTRACT_OK, 0, 4100); /* nobody watching: nothing to send again */
    CHECK(!go(9000));

    /* the clock of the last connection still dates a record made with no cloud */
    c = private_;
    CHECK(devui_contract_init(&eng, &c, 9, 0, 1));
    private_t p;
    uint32_t n;
    memset(&p, 0, sizeof p);
    connect_ok(0, 1700000000000u, 0);
    devui_contract_offline(&eng);
    CHECK(devui_contract_publish(&eng, &p, 5000));
    CHECK((devui_contract_record(&eng, &n)[1] & 1u) != 0 && devui_get_u32(devui_contract_record(&eng, &n) + 22) == (uint32_t)1700000005000u);
    devui_contract_adopt(&eng, 2, 10); /* that record is of the other owner */
    CHECK(status().series == 10);
}

/* A text a snprintf cut in the middle of a character: a page would refuse the whole message. */
static void texts(void)
{
    static const struct {
        const char *in, *out;
    } t[] = {
        {"abc\xC3", "abc"},          {"\xE2\x82", ""},           {"a\xE2\x82\xAC", "a\xE2\x82\xAC"}, {"a\xED\xA0\x80", "a"},
        {"\xF0\x9F\x98\x80!", "\xF0\x9F\x98\x80!"}, {"\xF5\x80\x80\x80", ""}, {"a\xC0\x80", "a"},
        {"12345678901\xC3\xA3", "12345678901"}, {"123456789012", "123456789012"}, {"1234567890123", "123456789012"},
    };
    CHECK(devui_contract_init(&eng, &full, 9, 0, 1));
    devui_contract_online(&eng, false, 0, 0);
    devui_contract_page(&eng, CLOUD, true);
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        full_t s = reading();
        const size_t n = strlen(t[i].out);
        memset(s.note, 0, sizeof s.note);
        memcpy(s.note, t[i].in, strlen(t[i].in));
        put(&s, 1000 * (i + 1));
        devui_contract_want(&eng, CLOUD);
        CHECK(go(1000 * (i + 1)) && m.len == 15 + 15 + 1 + n && msg[30] == n && memcmp(msg + 31, t[i].out, n) == 0);
    }
}

/* ---- the simulation -------------------------------------------------------------------------------------------------- */

static uint64_t rng;
static uint32_t rnd(uint32_t n)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return (uint32_t)((rng >> 20) % n);
}

/* A state whose fields all come from one number, so that a mix of two shows */
typedef struct {
    float value;   /* both */
    bool relay;    /* both, urgent */
    char tag[9];   /* both, or only the history */
    uint32_t seed; /* screen */
    uint16_t left; /* screen */
} sim_t;

#define SIM_FIELDS(tag_to)                                                 \
    {                                                                      \
        {offsetof(sim_t, value), 10, 10, 0, DEVUI_CT_DECIMAL, S | H | N},  \
        {offsetof(sim_t, relay), 0, 1, 0, DEVUI_CT_BOOL, S | H | U},       \
        {offsetof(sim_t, tag), 0, 1, 8, DEVUI_CT_TEXT, tag_to},            \
        {offsetof(sim_t, seed), 0, 1, 0, DEVUI_CT_UINT32, S},              \
        {offsetof(sim_t, left), 0, 1, 0, DEVUI_CT_COUNTDOWN, S},           \
    }
static const devui_contract_field_t sim_both[] = SIM_FIELDS(S | H), sim_hidden[] = SIM_FIELDS(H);
static uint32_t sim_work[(DEVUI_CONTRACT_WORK(18u, 12u, 5u) + 3u) / 4u];

#define MADE 60000u
typedef struct {
    uint32_t series, number, owner;
    uint64_t at; /* the board's clock; UTC is + utc_base */
    uint8_t len, v[12];
    bool stored, refused;
} made_t;
static made_t made[MADE];
static uint32_t made_n;

static uint8_t value_bytes(const sim_t *s, uint8_t *v)
{
    const int16_t w = (int16_t)lroundf(s->value * 10);
    const uint8_t n = (uint8_t)strlen(s->tag);
    devui_put_u16(v, (uint16_t)w);
    v[2] = s->relay;
    v[3] = n;
    memcpy(v + 4, s->tag, n);
    return (uint8_t)(4 + n);
}

static made_t *find(uint32_t series, uint32_t number)
{
    for (uint32_t i = made_n; i-- > 0;) {
        if (made[i].series == series && made[i].number == number) {
            return &made[i];
        }
    }
    return NULL;
}

/* The page of §3.1, for the sim's contracts */
typedef struct {
    bool valid, behind;
    uint16_t number;
    int16_t value;
    bool relay;
    uint32_t seed;
    uint16_t left;
    char tag[9];
} page_t;

enum { P_WHOLE, P_CHANGED, P_SAME, P_MISSED, P_REFUSED };

static int page_read(page_t *g, const devui_contract_t *c, const uint8_t *b, uint32_t n)
{
    const bool tag_seen = !c->history_only;
    const uint32_t fields = tag_seen ? 5 : 4;
    uint32_t i = 1, mask = 0;
    page_t x = *g;
    int kind;
    if (n < 5 || (b[0] & 0xF8u) != 0xD0u || (b[0] & 1u) == 0) return P_REFUSED;
    const bool sample = (b[0] & 2u) != 0;
    if (sample) {
        const uint32_t k = devui_get_u16(b + 9);
        if (!tag_seen) return P_REFUSED; /* the cloud takes it out */
        x.value = (int16_t)devui_get_u16(b + 11);
        x.relay = b[13] != 0;
        memset(x.tag, 0, sizeof x.tag);
        memcpy(x.tag, b + 15, b[14]);
        if (k != 4u + b[14]) return P_REFUSED;
        i = 11 + k;
    }
    if (devui_get_u16(b + i) != c->version) return P_REFUSED;
    x.number = devui_get_u16(b + i + 2);
    i += 4;
    if ((b[0] & 4u) != 0) {
        kind = P_WHOLE;
        if (memcmp(b + i, c->hash, 4) != 0) return P_REFUSED;
        i += 10;
        mask = (1u << fields) - 1u;
    } else if (i == n) {
        kind = sample ? P_CHANGED : P_SAME;
    } else {
        kind = P_CHANGED;
        mask = b[i++];
    }
    if (sample && kind == P_WHOLE) mask &= ~7u;
    if (sample && (mask & 7u) != 0) return P_REFUSED;
    if (mask & 1u) x.value = (int16_t)devui_get_u16(b + i), i += 2;
    if (mask & 2u) x.relay = b[i++] != 0;
    if (tag_seen && (mask & 4u)) {
        memset(x.tag, 0, sizeof x.tag);
        memcpy(x.tag, b + i + 1, b[i]);
        i += 1u + b[i];
    }
    if (mask & (tag_seen ? 8u : 4u)) x.seed = devui_get_u32(b + i), i += 4;
    if (mask & (tag_seen ? 16u : 8u)) x.left = devui_get_u16(b + i), i += 2;
    if (i != n) return P_REFUSED;
    if (kind != P_WHOLE && (!g->valid || g->behind || x.number != (uint16_t)(g->number + (kind == P_CHANGED)))) {
        g->behind = true;
        return P_MISSED;
    }
    *g = x;
    g->valid = true;
    g->behind = false;
    return kind;
}

/* The cloud of §5, strict: it stores in order, one interval at a time, and after a retry only a restart. */
typedef struct {
    bool on, contract, deaf;
    uint32_t series, generation;
    uint64_t ref;
    uint32_t wait[4096];  /* indexes in made[]: with no answer yet */
    uint32_t waiting;
    uint32_t last;        /* the last number of the run */
    uint32_t run_series;
    uint64_t since;
    /* the answers on their way: delivered after a delay */
    struct {
        uint64_t at;
        uint8_t result;
        uint32_t series, first, last, after;
    } out[2048];
    uint32_t outs;
    bool now;
    uint32_t restarts, blocks, loose, confirms;
} cloud_t;
static cloud_t cl;
static uint64_t utc_base;
static uint32_t owner; /* the board's, as the cloud knows it */

/* The app's card, with buffer "app" */
static struct {
    uint8_t rec[MADE][DEVUI_CONTRACT_RECORD_HEADER + 12];
    uint32_t n, first; /* the ones before first may be deleted */
    bool asked;
    uint64_t at;
    devui_contract_ask_t ask;
} card;

static void cloud_answer(uint8_t result, uint32_t series, uint32_t first, uint32_t last, uint32_t after, uint64_t now)
{
    if (cl.outs == 2048) {
        CHECK(cl.outs < 2048); /* the test's own room */
        return;
    }
    const uint64_t at = now + 20 + rnd(400);
    cl.out[cl.outs].at = cl.outs != 0 && cl.out[cl.outs - 1].at > at ? cl.out[cl.outs - 1].at : at;
    cl.out[cl.outs].result = result;
    cl.out[cl.outs].series = series;
    cl.out[cl.outs].first = first;
    cl.out[cl.outs].last = last;
    cl.out[cl.outs++].after = after;
}

static uint32_t mute, muted;

static void cloud_store(uint64_t now, uint32_t fail)
{
    cl.now = false;
    if (cl.waiting == 0) {
        return;
    }
    const uint32_t first = made[cl.wait[0]].number, last = made[cl.wait[cl.waiting - 1]].number;
    const uint32_t series = made[cl.wait[0]].series;
    if (rnd(100) < fail) {
        const bool quota = rnd(4) == 0;
        cl.deaf = true;
        if (mute != 0 && rnd(100) < mute) {
            muted++;
            cl.waiting = 0;
            return;
        }
        cloud_answer(quota ? 2 : rnd(6) == 0 ? 99 : 1, series, first, last, quota ? 0 : 1000 + rnd(9000), now);
    } else {
        const bool refuse = fail != 0 && rnd(60) == 0;
        for (uint32_t i = 0; i < cl.waiting; i++) {
            if (refuse) {
                made[cl.wait[i]].refused = true;
            } else {
                made[cl.wait[i]].stored = true;
            }
        }
        cl.confirms++;
        cloud_answer(refuse ? 4 : 0, series, first, last, 0, now);
    }
    cl.waiting = 0;
}

/* Everything joined is of another owner: thrown away, and said so (§5). */
static void cloud_disown(uint64_t now)
{
    if (cl.waiting != 0) {
        for (uint32_t i = 0; i < cl.waiting; i++) {
            made[cl.wait[i]].refused = true;
        }
        cloud_answer(3, made[cl.wait[0]].series, made[cl.wait[0]].number, made[cl.wait[cl.waiting - 1]].number, 0, now);
        cl.waiting = 0;
    }
}

static void cloud_sample(uint32_t series, uint32_t number, uint32_t generation, uint64_t when, const uint8_t *v,
                         uint32_t len, uint32_t slack, uint64_t now)
{
    made_t *x = find(series, number);
    CHECK(x != NULL);
    if (x == NULL) {
        return;
    }
    CHECK(x->len == len && memcmp(x->v, v, len) == 0 && x->owner == generation);
    if (when != 0) {
        const uint64_t want = x->at + utc_base;
        CHECK((when > want ? when - want : want - when) <= slack);
    }
    if (cl.waiting != 0 && (cl.run_series != series || number <= cl.last)) {
        CHECK(cl.run_series != series); /* out of order inside a series with no restart: never */
        cloud_store(now, 0);
    }
    if (generation != owner) {
        cloud_store(now, 0);
        cl.wait[cl.waiting++] = (uint32_t)(x - made);
        cloud_disown(now);
        return;
    }
    if (cl.waiting == 0) {
        cl.since = now;
    }
    if (cl.waiting < 4096) {
        cl.wait[cl.waiting++] = (uint32_t)(x - made);
    }
    cl.run_series = series;
    cl.last = number;
}

static void cloud_take(const uint8_t *b, uint32_t n, uint8_t frame, uint64_t now, const devui_contract_t *c)
{
    CHECK(cl.on);
    if (frame == DEVUI_CONTRACT_FRAME_CONTRACT) {
        CHECK(n == 40 + 23 + 11 && memcmp(b + 37, "sim", 3) == 0);
        cl.series = devui_get_u32(b + 43);
        cl.generation = devui_get_u32(b + 51);
        cl.ref = devui_get_u64(b + 55);
        cl.contract = true;
        return;
    }
    CHECK(cl.contract);
    if ((b[0] & 8u) != 0) {
        const uint32_t count = devui_get_u16(b + 25), series = devui_get_u32(b + 1), first = devui_get_u32(b + 5);
        const uint32_t period = devui_get_u32(b + 21);
        const uint64_t t0 = devui_get_u32(b + 15) | (uint64_t)devui_get_u16(b + 19) << 32;
        uint32_t i = 27;
        cl.blocks++;
        CHECK(devui_get_u16(b + 13) == c->version);
        if ((b[0] & 1u) != 0) {
            cl.deaf = false;
            cl.waiting = 0;
            cl.restarts++;
        }
        for (uint32_t k = 0; k < count && !cl.deaf; k++) {
            const uint32_t len = devui_get_u16(b + i);
            cloud_sample(series, first + k, devui_get_u32(b + 9), t0 != 0 ? t0 + (uint64_t)k * period : 0, b + i + 2, len, 1000 + period / 10, now);
            i += 2 + len;
        }
        CHECK(cl.deaf || i == n);
        cl.now = cl.now || (b[0] & 4u) != 0;
        return;
    }
    if ((b[0] & 2u) != 0) {
        cl.loose++;
        if (!cl.deaf) {
            cloud_sample(cl.series, devui_get_u32(b + 1), cl.generation, cl.ref + devui_get_u32(b + 5), b + 11, devui_get_u16(b + 9), 0, now);
        }
    }
}

typedef struct {
    const char *name;
    bool app, hidden;
    uint32_t history; /* bytes */
    devui_contract_rates_t rates;
    uint32_t fail, cut; /* percent of the stores that fail; a cut each so many s */
    uint32_t down;      /* s without a connection, at most */
    uint32_t hours;
    bool enough;        /* the memory is enough: nothing may be lost */
    uint32_t mute;      /* percent of the refusals that the board never hears of */
} sim_case_t;

static uint32_t give_tries;

static void simulate(const sim_case_t *k, uint64_t seed)
{
    static uint32_t ring[16384];
    static uint8_t buf[1024];
    const int before = devui_test_failures;
    devui_contract_t c = {"sim", k->hidden ? sim_hidden : sim_both, 5, 3, {1, 2, 3, 4}, k->rates, sizeof(sim_t), 12, true, k->hidden,
                          k->app, sim_work, sizeof sim_work, k->app ? NULL : ring, k->app ? 0 : k->history};
    devui_contract_rates_t rates2 = k->rates;
    page_t here, there;
    sim_t s;
    uint64_t t = 1 + seed % 5000, cut_at = 0, up_at = 0, change_at = 0, quota_at = 0, publish_at = 0;
    const uint64_t end = t + (uint64_t)k->hours * 3600000u, calm = end - 1800000u;
    uint64_t here_at = 0, there_at = 0, seen_at = 0;
    bool shown = false;
    uint32_t acked = 0, bytes = 0, frames = 0, missed = 0, boots = 1, owners = 1;
    rng = seed * 0x9E3779B97F4A7C15u + 1;
    memset(&cl, 0, sizeof cl);
    memset(&s, 0, sizeof s);
    memset(&here, 0, sizeof here);
    memset(&there, 0, sizeof there);
    made_n = 0;
    mute = k->mute;
    muted = 0;
    owner = 1;
    card.n = card.first = 0;
    card.asked = false;
    utc_base = 1700000000000u;
    rates2.history_every *= 2;
    CHECK(devui_contract_init(&eng, &c, 1 + rnd(0xFFFFFFFE), (uint16_t)rnd(65536), owner));
    for (; t < end; t += 10 + rnd(20)) {
        const bool quiet = t >= calm; /* the last half hour: everything works, and all has to be there at its end */
        /* the firmware */
        if (t >= change_at) {
            s.seed = rnd(1000000);
            s.value = rnd(10) == 0 ? (float)NAN : (float)rnd(3000) / 10.0f;
            if (s.value != s.value) s.value = 77;
            s.relay = rnd(8) == 0 ? !s.relay : s.relay;
            snprintf(s.tag, sizeof s.tag, "%.*s", (int)rnd(9), "abcdefgh");
            s.left = (uint16_t)rnd(500);
            change_at = t + 100 + rnd(9000);
        }
        if (t >= publish_at) {
            if (devui_contract_publish(&eng, &s, t)) {
                CHECK(made_n < MADE);
                made_t *x = &made[made_n];
                memset(x, 0, sizeof *x);
                x->series = status().series;
                x->number = status().next - 1;
                x->at = t;
                x->owner = owner;
                x->len = value_bytes(&s, x->v);
                made_n++;
                if (k->app) {
                    uint32_t len;
                    const uint8_t *r = devui_contract_record(&eng, &len);
                    CHECK(r != NULL && len == 28u + x->len && len <= sizeof card.rec[0]);
                    memcpy(card.rec[card.n++], r, len);
                }
            }
            /* now and then the firmware stops for a while */
            publish_at = t + (rnd(20000) == 0 ? rnd(30000) : rnd(60));
        }
        /* a restart of the board, with the card */
        if (k->app && !quiet && rnd(400000) == 0) {
            boots++;
            cl.on = cl.contract = false;
            cl.waiting = cl.outs = 0;
            shown = false;
            card.asked = false;
            memset(&here, 0, sizeof here);
            CHECK(devui_contract_init(&eng, &c, 1 + rnd(0xFFFFFFFE), (uint16_t)rnd(65536), owner));
            cut_at = up_at = 0;
        }
        /* another owner, with samples waiting everywhere */
        if (!quiet && rnd(300000) == 0) {
            owner++;
            owners++;
            cloud_disown(t);
            devui_contract_owner(&eng, owner, 1 + rnd(0xFFFFFFFE));
            for (uint32_t i = 0; i < made_n && !k->app; i++) {
                made[i].refused = made[i].refused || !made[i].stored; /* the ring lets them go */
            }
        }
        /* the connection */
        if (!cl.on && t >= up_at) {
            memset(&cl.on, 0, offsetof(cloud_t, restarts) - offsetof(cloud_t, on));
            cl.on = true;
            memset(&there, 0, sizeof there);
            devui_contract_online(&eng, true, t + utc_base, t);
            cut_at = t + (uint64_t)(1 + rnd(k->cut * 2)) * 1000u;
            quota_at = 0;
            shown = false;
        } else if (cl.on && !quiet && t >= cut_at) {
            if (rnd(2) == 0) cloud_store(t, 0); /* it keeps what it joined, or fell itself */
            cl.on = cl.contract = false;
            cl.waiting = cl.outs = 0;
            card.asked = false;
            devui_contract_offline(&eng);
            up_at = t + rnd(k->down * 1000u + 1u);
        }
        if (cl.on && cl.contract && eng.mode != DEVUI_CONTRACT_MODE_ALL && rnd(20) == 0) {
            answer(DEVUI_CONTRACT_OK, rnd(2) == 0, t);
            seen_at = t;
        }
        if (cl.on && eng.mode == DEVUI_CONTRACT_MODE_ALL && rnd(3000) == 0) { /* somebody looks, or stops, or new rates */
            devui_contract_down_t d;
            memset(&d, 0, sizeof d);
            d.has_watch = true;
            d.watch = eng.watch == 0;
            seen_at = t;
            d.has_rates = rnd(4) == 0;
            d.rates = rnd(2) == 0 ? k->rates : rates2;
            CHECK(devui_contract_received(&eng, &d, t));
        }
        if (cl.on && rnd(4000) == 0) {
            devui_contract_page(&eng, CLOUD, !shown);
            shown = !shown;
        }
        if (rnd(4000) == 0) {
            const bool open = eng.pages[1] == 0;
            devui_contract_page(&eng, LOCAL, open);
            memset(&here, 0, sizeof here);
        }
        if (rnd(3000) == 0) devui_contract_want(&eng, rnd(2) == 0 && cl.on ? CLOUD : LOCAL);
        if (cl.on && rnd(20000) == 0) devui_contract_flush(&eng);
        /* the cloud's side */
        if (cl.on && cl.contract && (cl.now || (cl.waiting != 0 && t - cl.since >= 60000) || (!k->app && cl.waiting * 12 >= k->history / 2))) {
            cloud_store(t, quiet ? 0 : k->fail);
        }
        while (cl.outs != 0 && t >= cl.out[0].at) {
            if (cl.out[0].result == 2) quota_at = t + 5000 + rnd(60000);
            const bool tell = devui_contract_ack(&eng, cl.out[0].result, cl.out[0].series, cl.out[0].first, cl.out[0].last, cl.out[0].after, t);
            CHECK(tell == (k->app && (cl.out[0].result == 0 || cl.out[0].result == 3 || cl.out[0].result == 4)));
            if (tell) { /* the app deletes up to there */
                uint32_t upto = card.first;
                for (uint32_t i = card.first; i < card.n; i++) {
                    if (made[i].series == cl.out[0].series && made[i].number <= cl.out[0].last) upto = i + 1;
                }
                while (card.first < upto) {
                    CHECK(made[card.first].stored || made[card.first].refused);
                    card.first++;
                }
            }
            acked++;
            memmove(&cl.out[0], &cl.out[1], --cl.outs * sizeof cl.out[0]);
        }
        if (quota_at != 0 && t >= quota_at) {
            quota_at = 0;
            answer(DEVUI_CONTRACT_OK, eng.watch, t);
        }
        /* the port */
        for (int turns = 0; turns < 20; turns++) {
            const uint32_t room = rnd(10) == 0 ? rnd(300) : 758;
            if (!devui_contract_next(&eng, buf, sizeof buf, room, 384, rnd(8) != 0, t, &m)) {
                break;
            }
            CHECK((m.to & CLOUD) == 0 ? (buf[0] & 2u) == 0 : cl.on && m.len <= room);
            const uint8_t took = rnd(12) == 0 ? (uint8_t)(m.to & rnd(4)) : m.to;
            if ((took & CLOUD) != 0) {
                frames++;
                bytes += m.len;
                cloud_take(buf, m.len, m.frame, t, &c);
            }
            devui_contract_sent(&eng, took, t);
            if (m.block || m.frame == DEVUI_CONTRACT_FRAME_CONTRACT || (buf[0] & 1u) == 0) {
                continue;
            }
            const uint32_t n = devui_contract_for_screens(&c, buf, m.len);
            for (int w = 0; w < 2; w++) {
                page_t *g = w == 0 ? &there : &here;
                if ((took & (w == 0 ? CLOUD : LOCAL)) == 0) {
                    continue;
                }
                const int r = page_read(g, &c, buf, n);
                CHECK(r != P_REFUSED);
                missed += r == P_MISSED;
                *(w == 0 ? &there_at : &here_at) = t;
                if (r == P_WHOLE && (buf[0] & 2u) == 0) { /* exactly the last state published */
                    CHECK(g->value == (int16_t)lroundf(eng.started ? s.value * 10 : 0) || publish_at > t || change_at > t);
                }
            }
        }
        /* whoever is watching always hears of the board */
        if (eng.pages[1] != 0 && here.valid) {
            CHECK(t - here_at <= k->rates.screen_alive + 3000 + 31000);
        }
        if (cl.on && eng.watch != 0 && there.valid && eng.mode == DEVUI_CONTRACT_MODE_ALL && !eng.announce) {
            CHECK(t - (there_at > seen_at ? there_at : seen_at) <= k->rates.screen_alive + 3000 + 31000);
        }
        /* the app's task, slow */
        if (k->app && devui_contract_ask(&eng, 758, 384, t, &card.ask)) {
            card.asked = true;
            card.at = t + rnd(1500);
        }
        if (k->app && card.asked && t >= card.at && rnd(100) != 0) {
            static uint8_t some[3000];
            uint32_t i = card.first, n = 0, taken = 0, used;
            card.asked = false;
            give_tries++;
            if (card.ask.series != 0) {
                while (i > 0 && !(made[i - 1].series == card.ask.series && made[i - 1].number == card.ask.after)) {
                    i--;
                }
                if (i == 0) {
                    for (i = card.first; i < card.n && !(made[i].series == card.ask.series && made[i].number == card.ask.after); i++) {
                    }
                    CHECK(i < card.n);
                    i++;
                }
            }
            for (; i < card.n && n + devui_get_u16(card.rec[i] + 2) <= sizeof some && taken < 100; i++, taken++) {
                memcpy(some + n, card.rec[i], devui_get_u16(card.rec[i] + 2));
                n += devui_get_u16(card.rec[i] + 2);
            }
            if (n == 0) {
                const devui_contract_give_t r = devui_contract_give(&eng, card.ask.id, some, 0, buf, sizeof buf, 758, 384, t, &m, &used);
                CHECK(r == DEVUI_CONTRACT_GIVE_END || r == DEVUI_CONTRACT_GIVE_LATER);
            }
            for (uint32_t at = 0; at < n;) {
                const devui_contract_give_t r = devui_contract_give(&eng, card.ask.id, some + at, n - at, buf, sizeof buf, 758, 384, t, &m, &used);
                CHECK(r == DEVUI_CONTRACT_GIVE_BUILT || r == DEVUI_CONTRACT_GIVE_LATER);
                if (r != DEVUI_CONTRACT_GIVE_BUILT) {
                    break;
                }
                CHECK(m.block && m.to == CLOUD && m.len <= 384 && used != 0);
                const bool ok = rnd(15) != 0;
                if (ok) {
                    cloud_take(buf, m.len, m.frame, t, &c);
                }
                devui_contract_sent(&eng, ok ? CLOUD : 0, t);
                if (!ok) {
                    break;
                }
                at += used;
            }
        }
        /* what the board let go was stored, or it says that it lost it */
        if (!k->app) {
            static uint32_t gone, lost;
            if (made_n <= 1) gone = lost = 0;
            const devui_contract_status_t q = status();
            for (; gone < made_n && (made[gone].series != q.series || made[gone].number - q.first >= 0x80000000u); gone++) {
                lost += !made[gone].stored && !made[gone].refused;
            }
            CHECK(lost <= q.dropped);
            CHECK(!k->enough || q.dropped == 0);
        }
        if (devui_test_failures > before + 5) {
            break;
        }
    }
    uint32_t stored = 0, refused = 0, lost = 0, waiting = 0;
    for (uint32_t i = 0; i < made_n; i++) {
        stored += made[i].stored;
        refused += !made[i].stored && made[i].refused;
        if (!made[i].stored && !made[i].refused) {
            if (i + 200 >= made_n && t - made[i].at < 400000) {
                waiting++;
            } else {
                lost++;
            }
        }
    }
    CHECK(lost <= status().dropped);
    CHECK(!k->enough || lost == 0);
    CHECK(k->enough || k->app || status().dropped > 0); /* the case is of a memory that is not enough */
    CHECK(stored > 0 && acked > 0 && missed == 0);
    CHECK((muted > 0) == (k->mute != 0));
    printf("  %-34s %6u samples: %u stored, %u refused, %u lost, %u waiting; %u restarts, %u blocks, %u loose, "
           "%u boots, %u owners; %u frames, %u B\n",
           k->name, made_n, stored, refused, lost, waiting, cl.restarts, cl.blocks, cl.loose, boots, owners, frames, bytes);
    if (devui_test_failures != before) {
        fprintf(stderr, "  in the simulation \"%s\", seed %llu\n", k->name, (unsigned long long)seed);
    }
}

static void simulations(uint64_t seed)
{
    static const sim_case_t cases[] = {
        {"each sample as it is made", false, false, 8192, {2000, 30000, 60000, 0, 4000, 0, 0, 0, 1}, 10, 600, 60, 8, true, 0},
        {"a field only of the history", false, true, 8192, {4000, 10000, 20000, 300000, 2000, 0, 0, 0, 1}, 10, 300, 60, 8, true, 0},
        {"packets of 1 min or 20 samples", false, false, 8192, {2000, 30000, 60000, 0, 2000, 60000, 20, 0, 1}, 10, 600, 60, 8, true, 0},
        {"a memory too small for the falls", false, false, 1024, {2000, 30000, 60000, 0, 2000, 0, 0, 0, 0}, 25, 200, 900, 8, false, 0},
        {"the app keeps them", true, false, 0, {2000, 30000, 60000, 0, 4000, 0, 0, 0, 1}, 10, 600, 300, 8, true, 0},
        {"the app keeps them, in packets", true, true, 0, {4000, 30000, 60000, 0, 2000, 60000, 0, 0, 1}, 10, 600, 300, 8, true, 0},
        /* one connection for hours, so nothing but the board's own time brings them back */
        {"refusals that never arrive", false, false, 8192, {2000, 30000, 60000, 0, 2000, 0, 0, 0, 1}, 5, 100000, 60, 8, true, 60},
        {"the same, and the app keeps them", true, false, 0, {2000, 30000, 60000, 0, 4000, 0, 0, 0, 1}, 5, 100000, 60, 8, true, 60},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        simulate(&cases[i], seed + i);
    }
}

/* ---- buffer "app", rule by rule ---------------------------------------------------------------------------------------- */

static void put_time(uint8_t *p, uint64_t v)
{
    devui_put_u32(p, (uint32_t)v);
    devui_put_u16(p + 4, (uint16_t)(v >> 32));
}

static void app(void)
{
    static uint8_t rec[8][128], all[1024];
    static private_t s;
    devui_contract_ask_t ask;
    devui_contract_t c = private_;
    uint32_t len = 0, used, n = 0;
    c.rates.history_every = 4000;
    c.rates.send_time = c.rates.send_samples = 0;
    c.rates.screen_idle = 0;
    s.raw.len = 3;
    CHECK(devui_contract_init(&eng, &c, 77, 0, 4));
    CHECK(devui_contract_record(&eng, &len) == NULL);
    for (uint32_t i = 0; i < 3; i++) {
        s.power = (float)i;
        CHECK(devui_contract_publish(&eng, &s, i * 4000u));
        const uint8_t *r = devui_contract_record(&eng, &len);
        CHECK(r != NULL && len == 28 + 10 && r[0] == 1 && r[1] == DEVUI_CONTRACT_RECORD_VARIABLE && devui_get_u32(r + 8) == i + 1);
        memcpy(rec[i], r, len);
        memcpy(all + n, r, len);
        n += len;
    }
    CHECK(!devui_contract_ask(&eng, 4000, 2000, 9000, &ask));
    connect_ok(0, 1700000009000u, 9000);
    CHECK(!go(9000)); /* the older ones first */
    CHECK(devui_contract_ask(&eng, 4000, 2000, 9000, &ask) && ask.series == 0 && ask.after == 0 && ask.bytes == 1973);
    CHECK(!devui_contract_ask(&eng, 4000, 2000, 18999, &ask) && devui_contract_ask(&eng, 4000, 2000, 19000, &ask));
    /* the hour comes with the connection, for the records of this boot */
    CHECK(devui_contract_give(&eng, ask.id, all, n, msg, sizeof msg, 4000, 2000, 19000, &m, &used) == DEVUI_CONTRACT_GIVE_BUILT);
    CHECK(used == n && MARKS(0xB) && m.len == 27 + 3 * 12 && devui_get_u32(msg + 1) == 77 && devui_get_u32(msg + 5) == 1 &&
          devui_get_u32(msg + 9) == 4 && devui_get_u16(msg + 25) == 3 && devui_get_u32(msg + 15) == (uint32_t)1700000000000u);
    devui_contract_sent(&eng, CLOUD, 19000);
    CHECK(!devui_contract_ask(&eng, 4000, 2000, 19001, &ask) && status().pending); /* that was all */
    /* with nothing older, the next goes straight from the record */
    CHECK(devui_contract_publish(&eng, &s, 20000) && go(20000) && MARKS(2) && devui_get_u32(msg + 1) == 4 && devui_get_u32(msg + 5) == 11000);
    CHECK(devui_contract_ack(&eng, 0, 77, 1, 3, 0, 20001) && status().pending);
    CHECK(devui_contract_ack(&eng, 0, 77, 4, 4, 0, 20001) && !status().pending);
    /* before an update: the ones still with the app, and then the mark alone */
    eng.rates.send_time = 60000;
    for (uint32_t i = 0; i < 2; i++) {
        CHECK(devui_contract_publish(&eng, &s, 24000 + i * 4000u));
        memcpy(all + 38 * i, devui_contract_record(&eng, &len), 38);
    }
    CHECK(!go(28000) && !devui_contract_ask(&eng, 4000, 2000, 28000, &ask) && devui_contract_flush(&eng));
    CHECK(!go(28000) && devui_contract_ask(&eng, 4000, 2000, 28000, &ask) && ask.series == 77 && ask.after == 4);
    CHECK(devui_contract_give(&eng, ask.id - 1, all, 76, msg, sizeof msg, 4000, 2000, 28000, &m, &used) == DEVUI_CONTRACT_GIVE_LATER);
    CHECK(devui_contract_give(&eng, ask.id, all, 76, msg, sizeof msg, 4000, 2000, 28000, &m, &used) == DEVUI_CONTRACT_GIVE_BUILT && MARKS(0xA));
    devui_contract_sent(&eng, CLOUD, 28000);
    CHECK(go(28000) && MARKS(0xE) && m.len == 27 && !go(28000) && status().flushing);
    CHECK(devui_contract_ack(&eng, 0, 77, 5, 6, 0, 28001) && !status().flushing);
    eng.rates.send_time = 0;
    /* asked, answered with nothing, and the next one goes from the record again; refused by the queue, again from it */
    devui_contract_ack(&eng, 1, 77, 5, 6, 100, 28002);
    CHECK(devui_contract_ask(&eng, 4000, 2000, 28200, &ask) == false && !go(28102));
    CHECK(devui_contract_ask(&eng, 4000, 2000, 28200, &ask) && ask.series == 0);
    CHECK(devui_contract_give(&eng, ask.id, all, 0, msg, sizeof msg, 4000, 2000, 28200, &m, &used) == DEVUI_CONTRACT_GIVE_END);
    CHECK(status().unsent == status().next);
    CHECK(devui_contract_publish(&eng, &s, 32000) && next(32000) && m.block && MARKS(0xB)); /* the cloud waits for "restart" */
    devui_contract_sent(&eng, 0, 32000);
    CHECK(!go(32999) && go(33000) && MARKS(0xB) && devui_get_u32(msg + 5) == 7);
    /* an answer to a question of before the retry would skip what the cloud asked for again */
    CHECK(status().unsent == status().next);
    devui_contract_ack(&eng, 1, 77, 7, 7, 100, 33001);
    CHECK(!go(33101) && devui_contract_ask(&eng, 4000, 2000, 33101, &ask));
    devui_contract_ack(&eng, 1, 77, 7, 7, 100, 33102);
    CHECK(!go(33202));
    CHECK(devui_contract_give(&eng, ask.id, all, 38, msg, sizeof msg, 4000, 2000, 33202, &m, &used) == DEVUI_CONTRACT_GIVE_LATER);
    /* one of two given: the other is asked for */
    CHECK(devui_contract_ask(&eng, 4000, 2000, 33202, &ask) && ask.series == 0);
    CHECK(devui_contract_give(&eng, ask.id, all, 38, msg, sizeof msg, 4000, 2000, 33202, &m, &used) == DEVUI_CONTRACT_GIVE_BUILT);
    devui_contract_sent(&eng, CLOUD, 33202);
    CHECK(devui_contract_ask(&eng, 4000, 2000, 33202, &ask) && ask.series == 77 && ask.after == 5);
    devui_contract_owner(&eng, 5, 90); /* not before the CONTRACT of the new owner */
    CHECK(!devui_contract_ask(&eng, 4000, 2000, 60000, &ask));

    /* the end of a series with one that had no answer: it goes again, with "restart", before the ones of the new */
    CHECK(devui_contract_init(&eng, &c, 77, 0, 4));
    connect_ok(0, 1700000000000u, 0);
    CHECK(devui_contract_ask(&eng, 4000, 2000, 0, &ask));
    CHECK(devui_contract_give(&eng, ask.id, all, 0, msg, sizeof msg, 4000, 2000, 0, &m, &used) == DEVUI_CONTRACT_GIVE_END);
    CHECK(devui_contract_publish(&eng, &s, 0) && devui_contract_flush(&eng) && go(0)); /* from the record */
    devui_contract_ack(&eng, 1, 77, 1, 1, 100, 1);
    CHECK(devui_contract_publish(&eng, &s, 4000) && !go(4000) && status().unsent == 2);
    CHECK(devui_contract_ask(&eng, 4000, 2000, 4000, &ask));
    CHECK(devui_contract_give(&eng, ask.id, all, 0, msg, sizeof msg, 4000, 2000, 4000, &m, &used) == DEVUI_CONTRACT_GIVE_END);
    CHECK(status().unsent == 3); /* the app lost both: neither is waited for */

    CHECK(devui_contract_init(&eng, &c, 77, 0, 4));
    connect_ok(0, 1700000000000u, 0);
    CHECK(devui_contract_ask(&eng, 4000, 2000, 0, &ask));
    CHECK(devui_contract_give(&eng, ask.id, all, 0, msg, sizeof msg, 4000, 2000, 0, &m, &used) == DEVUI_CONTRACT_GIVE_END);
    eng.unsent = eng.next = 0xFFFFFFFFu;
    eng.first_block = false;
    eng.app_open = true;
    CHECK(devui_contract_publish(&eng, &s, 0) && go(0) && MARKS(2));
    memcpy(all, devui_contract_record(&eng, &len), 38);
    CHECK(devui_contract_publish(&eng, &s, 4000) && status().series != 77 && status().next == 2);
    CHECK(go(4000) && m.frame == DEVUI_CONTRACT_FRAME_CONTRACT && !go(4000));
    CHECK(devui_contract_ask(&eng, 4000, 2000, 4000, &ask) && ask.series == 0);
    CHECK(devui_contract_give(&eng, ask.id, all, 38, msg, sizeof msg, 4000, 2000, 4000, &m, &used) == DEVUI_CONTRACT_GIVE_BUILT &&
          MARKS(0xB) && devui_get_u32(msg + 5) == 0xFFFFFFFFu);

    /* a loose one with no answer, and one more before an update: not a restart that starts after the first */
    CHECK(devui_contract_init(&eng, &c, 77, 0, 4));
    connect_ok(0, 1700000000000u, 0);
    CHECK(devui_contract_ask(&eng, 4000, 2000, 0, &ask));
    CHECK(devui_contract_give(&eng, ask.id, all, 0, msg, sizeof msg, 4000, 2000, 0, &m, &used) == DEVUI_CONTRACT_GIVE_END);
    CHECK(devui_contract_publish(&eng, &s, 0) && go(0) && MARKS(2));
    CHECK(devui_contract_publish(&eng, &s, 4000));
    eng.app_back = false;
    eng.flush = 1;
    CHECK(!go(4000) && devui_contract_ask(&eng, 4000, 2000, 4000, &ask) && ask.series == 0);

    /* loose ones with no answer, and then two more: the first block says "restart", so it starts at the oldest */
    CHECK(devui_contract_init(&eng, &c, 77, 0, 4));
    connect_ok(0, 1700000000000u, 0);
    CHECK(devui_contract_ask(&eng, 4000, 2000, 0, &ask));
    CHECK(devui_contract_give(&eng, ask.id, all, 0, msg, sizeof msg, 4000, 2000, 0, &m, &used) == DEVUI_CONTRACT_GIVE_END);
    n = 0;
    for (uint32_t i = 0; i < 4; i++) {
        CHECK(devui_contract_publish(&eng, &s, i * 4000u));
        memcpy(all + n, devui_contract_record(&eng, &len), 38);
        n += 38;
        CHECK(i != 0 || (go(0) && MARKS(2)));
    }
    CHECK(devui_contract_ask(&eng, 4000, 2000, 12000, &ask) && ask.series == 0); /* with no next() before it */
    /* a jump of the numbers, another owner or another version: another block */
    devui_put_u32(all + 38 + 12, 3);
    devui_put_u16(all + 76 + 16, 6);
    for (uint32_t at = 0, i = 0; i < 4; i++, at += used) {
        CHECK(devui_contract_give(&eng, ask.id, all + at, n - at, msg, sizeof msg, 4000, 2000, 12000, &m, &used) == DEVUI_CONTRACT_GIVE_BUILT && used == 38);
        devui_contract_sent(&eng, CLOUD, 12000);
    }
    devui_put_u32(all + 38 + 12, 4);
    memcpy(all + 76, all + 114, 38); /* 1, 2, 4: the time of the third is late too, but within a period of 1 min */
    for (uint32_t i = 0; i < 3; i++) {
        devui_put_u32(all + 38 * i + 18, 60000);
        put_time(all + 38 * i + 22, 1700000000000u + i * 60000u);
    }
    CHECK(devui_contract_give(&eng, ask.id, all, 114, msg, sizeof msg, 4000, 2000, 12000, &m, &used) == DEVUI_CONTRACT_GIVE_BUILT && used == 76);

    /* another boot: the records of the last one, and of another version, in blocks of their own */
    devui_put_u16(rec[2] + 16, 6);
    rec[1][1] |= DEVUI_CONTRACT_RECORD_UTC;
    devui_put_u32(rec[1] + 22, 5000);
    CHECK(devui_contract_init(&eng, &c, 78, 0, 4));
    CHECK(devui_contract_publish(&eng, &s, 1000));
    memcpy(rec[3], devui_contract_record(&eng, &len), 38);
    connect_ok(0, 1700000100000u, 2000);
    CHECK(!go(2000) && devui_contract_ask(&eng, 4000, 2000, 2000, &ask) && ask.series == 0);
    for (int i = 0; i < 4; i++) {
        memcpy(all + 38 * i, rec[i], 38);
    }
    n = 0;
    for (int i = 0; i < 4; i++) {
        CHECK(devui_contract_give(&eng, ask.id, all + n, 38 * 4 - n, msg, sizeof msg, 4000, 2000, 2000, &m, &used) == DEVUI_CONTRACT_GIVE_BUILT);
        CHECK(used == 38 && MARKS(i == 0 ? 0xB : 0xA) && devui_get_u32(msg + 1) == (i < 3 ? 77u : 78u) && devui_get_u16(msg + 13) == (i == 2 ? 6 : 7));
        /* the clock of another boot is no hour; the record's own is */
        CHECK(devui_get_u32(msg + 15) == (i == 1 ? 5000u : i == 3 ? (uint32_t)1700000099000u : 0u));
        devui_contract_sent(&eng, CLOUD, 2000);
        n += used;
    }
    CHECK(!devui_contract_ask(&eng, 4000, 2000, 30000, &ask));
    /* what is not a record */
    CHECK(devui_contract_give(&eng, ask.id, all, 20, msg, sizeof msg, 4000, 2000, 2000, &m, &used) == DEVUI_CONTRACT_GIVE_BAD && used == 0);
    all[0] = 9;
    CHECK(devui_contract_give(&eng, ask.id, all, 38, msg, sizeof msg, 4000, 2000, 2000, &m, &used) == DEVUI_CONTRACT_GIVE_BAD && used == 38);
    all[0] = 1;
    CHECK(devui_contract_give(&eng, ask.id, all, 38, msg, sizeof msg, 30, 30, 2000, &m, &used) == DEVUI_CONTRACT_GIVE_LATER);
    devui_contract_offline(&eng);
    CHECK(devui_contract_give(&eng, ask.id, all, 38, msg, sizeof msg, 4000, 2000, 2000, &m, &used) == DEVUI_CONTRACT_GIVE_LATER);
}

static void init(void)
{
    devui_contract_t c = full;
    c.work_size = 2 * 30 + 1; /* the countdown takes 2 more */
    CHECK(devui_contract_init(&eng, &c, 0, 0, 0) && status().series == 1);
    c.work_size--;
    CHECK(!devui_contract_init(&eng, &c, 0, 0, 0));
    c = full;
    c.history_size = 60;
    CHECK(!devui_contract_init(&eng, &c, 1, 0, 0));
    c = private_;
    c.work_size = 2 * 8 + 1 + 28 + 71 - 1;
    CHECK(!devui_contract_init(&eng, &c, 1, 0, 0));
    c = full;
    c.sample_max = 4;
    CHECK(!devui_contract_init(&eng, &c, 1, 0, 0));
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: test_contract <contrato-1.vec> [seed]\n");
        return 2;
    }
    vectors(argv[1]);
    init();
    screen();
    counts();
    audiences();
    idle();
    rates();
    rates_early();
    samples();
    unanswered();
    wrap();
    packets();
    flush();
    between();
    texts();
    announce();
    connection();
    app();
    simulations(argc > 2 ? strtoull(argv[2], NULL, 10) : 1);
#ifdef DEVUI_PGM
    CHECK(flash_reads > 0);
#endif
    printf("the engine: %u B; the work of the vectors' contracts: %u, %u and %u B\n", (unsigned)sizeof eng,
           (unsigned)sizeof work_full, (unsigned)sizeof work_private, (unsigned)sizeof work_types);
    return TEST_RESULT();
}
