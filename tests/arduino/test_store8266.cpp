/* The ESP8266 port's storage (arduino/src/devui_8266_store.h) on the PC, against a NOR flash of the test: a 4 KB
 * sector whose writes only turn 1 into 0 and whose erase turns it all to 1, with a power cut that can stop it at any
 * byte (F2 review of 18/10).
 *
 *   - the log: values back after a "reboot", the last one wins, the same value never written again;
 *   - a record cut by a power cut is ignored and the next store compacts, keeping every whole value;
 *   - a compaction cut after its erase loses the sector (the residual risk of one sector, said here as it is);
 *   - the factory reset (store_reset) keeps the identity key, the product's mark, the floor and the owner keys of an
 *     OWNER_KEY (the key goes only with a new identity), and, cut at any step, it ends at the next boot with the notice
 *     to the cloud still to send (devui_reset_begin, spec §6.4); cut at any byte, the key is still there: it appends
 *     empty values instead of compacting, and an empty value reads as none;
 *   - the owner keys of an OWNER_KEY (P72 A1), a tag added after boards were written: none on an older log, 134 B back
 *     after a reboot and a compaction with every tag at its longest;
 *   - the rules that keep the compactions of an owned board rare: the limbo compacts past half, the store that gives
 *     the owner never compacts early, the window is written only when it moved enough;
 *   - the mark of the firmware's product (1.24.0, TAG_PKEY): stored at the first boot with none, nothing at the same,
 *     a reset asked (and nothing written) at another, stored as it is with keep_on_product_change; the factory reset
 *     keeps it; a log of before (no tag 17) only stores it, the values before it whole;
 *   - the account's preferences (1.32.2), in the sector's last 512 B: back after a reboot, the same never written again,
 *     unseen by a firmware of before (its log reads whole, before and after it writes), zeros in the chip once wiped (the
 *     limbo and the factory reset), and, cut at any byte, the old ones, the new ones or none, with the log untouched;
 *   - a board's life (pairing codes in the limbo, then connections with a window that moves with the fleet, a new
 *     gateway leaf every 60 days): the compactions with an owner, and the writes per connection, printed. */

#include "devui_8266_store.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

using namespace devui8266;

namespace {

int failures = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                             \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

/* --- the NOR flash ------------------------------------------------------------------------------------------------ */

alignas(4) uint8_t sector[ST_SIZE];
long budget = -1;       /* bytes the chip still writes before the power goes (-1: no cut) */
bool power_off = false; /* the budget ran out: from then on the chip does nothing, an erase included */
unsigned writes, erases, bytes_written;

bool f_read(uint32_t off, void *buf, size_t n)
{
    if (off % 4 != 0 || n % 4 != 0 || ((uintptr_t)buf & 3u) != 0 || off + n > ST_SIZE) {
        std::fprintf(stderr, "read out of the rules: off %u n %zu\n", (unsigned)off, n);
        std::abort();
    }
    std::memcpy(buf, sector + off, n);
    return true;
}

bool f_write(uint32_t off, const void *buf, size_t n)
{
    if (off % 4 != 0 || n % 4 != 0 || ((uintptr_t)buf & 3u) != 0 || off + n > ST_SIZE) {
        std::fprintf(stderr, "write out of the rules: off %u n %zu\n", (unsigned)off, n);
        std::abort();
    }
    const uint8_t *b = (const uint8_t *)buf;
    writes++;
    for (size_t i = 0; i < n; i++) {
        if (power_off || budget == 0) {
            power_off = true;
            return false; /* the power went: the rest of the write never happens */
        }
        if (budget > 0) {
            budget--;
        }
        sector[off + i] &= b[i]; /* NOR: a bit goes from 1 to 0 only */
        bytes_written++;
    }
    return true;
}

bool f_erase()
{
    if (power_off) {
        return false;
    }
    erases++;
    std::memset(sector, 0xFF, sizeof sector);
    return true;
}

const StoreFlash FL = {f_read, f_write, f_erase};

/* A reboot: the port opens the log again, from the flash only */
Store boot()
{
    Store st{};
    budget = -1;
    power_off = false;
    store_open(st, &FL);
    return st;
}

int get_u32(Store &st, uint8_t tag, uint32_t *v)
{
    uint8_t b[4];
    int n = store_get(st, tag, b, sizeof b);
    if (n == 4) {
        *v = (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
    }
    return n;
}

void le32(uint8_t b[4], uint32_t v)
{
    b[0] = (uint8_t)v;
    b[1] = (uint8_t)(v >> 8);
    b[2] = (uint8_t)(v >> 16);
    b[3] = (uint8_t)(v >> 24);
}

bool put_u32(Store &st, uint8_t tag, uint32_t v)
{
    uint8_t b[4];
    le32(b, v);
    return store_put(st, tag, b, 4);
}

bool keeps_floor_only(uint8_t tag)
{
    return tag != TAG_FLOOR;
}

const uint8_t KEY[32] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
                         17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32};

bool key_is(Store &st, const uint8_t *k)
{
    uint8_t b[32];
    return store_get(st, TAG_KEY, b, sizeof b) == 32 && std::memcmp(b, k, 32) == 0;
}

/* --- the log ------------------------------------------------------------------------------------------------------ */

void test_log()
{
    std::memset(sector, 0x5A, sizeof sector); /* a factory firmware's leftovers: never the SDK's */
    Store st = boot();
    CHECK(st.dirty);
    CHECK(store_get(st, TAG_KEY, nullptr, 0) == -1);
    unsigned e = erases;
    CHECK(store_set(st, TAG_KEY, KEY, 32));
    CHECK(erases == e + 1u); /* the first store erases the leftovers */
    CHECK(put_u32(st, TAG_OGEN, 7));
    CHECK(put_u32(st, TAG_OGEN, 8));
    unsigned w = writes;
    CHECK(put_u32(st, TAG_OGEN, 8)); /* the same value: not written */
    CHECK(writes == w);
    st = boot();
    uint32_t v = 0;
    CHECK(!st.dirty);
    CHECK(key_is(st, KEY));
    CHECK(get_u32(st, TAG_OGEN, &v) == 4 && v == 8u);
    CHECK(store_get(st, TAG_FLOOR, nullptr, 0) == -1);
    /* a store with a value longer than its tag's is refused (nothing written) */
    uint8_t big[8] = {0};
    w = writes;
    CHECK(!store_set(st, TAG_OWNER, big, 2));
    CHECK(writes == w);
}

/* a record cut by a power cut: ignored, and the next store compacts keeping every whole value */
void test_cut_record()
{
    Store st = boot();
    uint8_t floor[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    CHECK(store_set(st, TAG_FLOOR, floor, 8));
    uint8_t base[40];
    std::memset(base, 'u', sizeof base);
    budget = 9; /* the header and 5 B of the value of the next record */
    CHECK(!store_set(st, TAG_PAIRBASE, base, sizeof base));
    st = boot();
    CHECK(st.dirty);
    CHECK(key_is(st, KEY));
    CHECK(store_get(st, TAG_PAIRBASE, base, sizeof base) == -1);
    unsigned e = erases;
    CHECK(put_u32(st, TAG_OGEN, 9));
    CHECK(erases == e + 1u); /* compacted */
    st = boot();
    uint32_t v = 0;
    uint8_t f[8];
    CHECK(!st.dirty && key_is(st, KEY));
    CHECK(get_u32(st, TAG_OGEN, &v) == 4 && v == 9u);
    CHECK(store_get(st, TAG_FLOOR, f, sizeof f) == 8 && std::memcmp(f, floor, 8) == 0);
}

/* a compaction cut after its erase: the sector reads as never written, the key with it (one sector's risk) */
void test_cut_compaction()
{
    alignas(4) uint8_t saved[ST_SIZE];
    std::memcpy(saved, sector, sizeof saved);
    Store st = boot();
    uint8_t v[4] = {1, 0, 0, 0};
    budget = 0; /* the power goes right after the erase: the compaction's first write never happens */
    CHECK(!store_compact(st, TAG_OGEN, v, 4, nullptr));
    st = boot();
    CHECK(st.dirty);
    CHECK(store_get(st, TAG_KEY, nullptr, 0) == -1); /* the new identity of a reset in the middle of a compaction */
    std::memcpy(sector, saved, sizeof saved);
    st = boot();
    CHECK(key_is(st, KEY));
}

/* a compaction that skips: everything but the floor */
void test_factory_reset()
{
    Store st = boot();
    uint8_t floor[8] = {9, 9, 9, 9, 9, 9, 9, 9};
    CHECK(store_set(st, TAG_FLOOR, floor, 8));
    uint8_t owned = OWNER_OWNED;
    CHECK(store_set(st, TAG_OWNER, &owned, 1));
    CHECK(store_compact(st, 0, nullptr, 0, keeps_floor_only));
    st = boot();
    uint8_t f[8];
    CHECK(store_get(st, TAG_KEY, nullptr, 0) == -1);
    CHECK(store_get(st, TAG_OWNER, f, 1) == -1);
    CHECK(store_get(st, TAG_FLOOR, f, sizeof f) == 8 && std::memcmp(f, floor, 8) == 0);
}

/* --- the rules ----------------------------------------------------------------------------------------------------- */

void fresh(Store &st, uint8_t owner)
{
    std::memset(sector, 0xFF, sizeof sector);
    st = boot();
    CHECK(store_set(st, TAG_KEY, KEY, 32));
    if (owner != 0) {
        CHECK(store_set(st, TAG_OWNER, &owner, 1));
    }
}

/* a pairing code of the limbo: 16 B, a different one each time */
bool code(Store &st, uint32_t i)
{
    uint8_t b[16];
    std::memset(b, 0, sizeof b);
    std::snprintf((char *)b, 9, "C%07u", (unsigned)(i % 10000000u));
    le32(b + 8, i);
    return store_put(st, TAG_PAIRCODE, b, sizeof b);
}

void test_limbo_compacts_at_half()
{
    Store st{};
    fresh(st, 1); /* the limbo */
    uint32_t most = 0;
    unsigned e = erases;
    for (uint32_t i = 0; i < 400; i++) {
        CHECK(code(st, i));
        most = st.end > most ? st.end : most;
    }
    CHECK(erases > e);
    CHECK(most <= ST_SIZE / 2 + 4u + 16u); /* never past half by more than one record */
    /* the store that gives the owner appends, even past half */
    while (st.end <= ST_SIZE / 2) {
        CHECK(code(st, 1000u + st.end));
    }
    e = erases;
    uint8_t owned = OWNER_OWNED;
    CHECK(store_put(st, TAG_OWNER, &owned, 1));
    CHECK(erases == e);
    /* with an owner, past half, a store appends until the sector is full */
    uint32_t w = 0;
    while (st.end + 8u <= ST_LOG_END) {
        CHECK(put_u32(st, TAG_OGEN, ++w));
        CHECK(erases == e);
    }
    CHECK(put_u32(st, TAG_OGEN, ++w)); /* full: now it compacts */
    CHECK(erases == e + 1u);
    st = boot();
    uint32_t v = 0;
    CHECK(key_is(st, KEY) && store_owned(st) && get_u32(st, TAG_OGEN, &v) == 4 && v == w);
}

void test_window()
{
    CHECK(window_keeps(10000, 5000) && window_keeps(10000, 12500) && window_keeps(10000, 10000));
    CHECK(!window_keeps(10000, 4999) && !window_keeps(10000, 12501));
    CHECK(window_keeps(0xFFFFFFFFu, 0xFFFFFFFFu));
    Store st{};
    fresh(st, OWNER_OWNED);
    uint32_t v = 0;
    CHECK(put_u32(st, TAG_WINDOW, 10000));
    unsigned w = writes;
    CHECK(put_u32(st, TAG_WINDOW, 12000) && put_u32(st, TAG_WINDOW, 6000)); /* kept: 10000 stays */
    CHECK(writes == w);
    CHECK(get_u32(st, TAG_WINDOW, &v) == 4 && v == 10000u);
    CHECK(put_u32(st, TAG_WINDOW, 13000));
    CHECK(get_u32(st, TAG_WINDOW, &v) == 4 && v == 13000u);
    CHECK(put_u32(st, TAG_WINDOW, 6000)); /* below half of 13000 */
    CHECK(get_u32(st, TAG_WINDOW, &v) == 4 && v == 6000u);
    /* other tags of 4 B are stored as they are */
    CHECK(put_u32(st, TAG_OGEN, 100) && put_u32(st, TAG_OGEN, 101));
    CHECK(get_u32(st, TAG_OGEN, &v) == 4 && v == 101u);
}

/* --- a board's life ------------------------------------------------------------------------------------------------ */

/* The window the gateway announces at connection n: fleet / rate (spec §10, D9), with the fleet online going from
 * 2,000 to 2,000 + swing and back each day (a connection every ~10 min: 144 a day) and a little noise, floor 5 s. */
uint32_t fleet_window(uint32_t n, uint32_t swing)
{
    uint32_t day = n % 144u;
    uint32_t online = 2000u + (day < 72u ? day : 144u - day) * swing / 72u + (n * 2654435761u >> 24) % 50u;
    uint32_t w = online * 1000u / 100u; /* 100 handshakes/s */
    return w < 5000u ? 5000u : w;
}

struct Life {
    unsigned compactions_owned;
    unsigned bytes_owned;
    unsigned connections;
};

Life life(uint32_t swing)
{
    Store st{};
    fresh(st, 1);
    /* 30 days in the limbo, a code every 10 min, and a window at each connection (one an hour) */
    for (uint32_t i = 0; i < 30u * 144u; i++) {
        CHECK(code(st, i));
        if (i % 6u == 0) {
            CHECK(put_u32(st, TAG_WINDOW, fleet_window(i, swing)));
        }
    }
    /* paired: the code goes, the owner and its generation come */
    uint8_t zero[16] = {0}, owned = OWNER_OWNED;
    CHECK(store_put(st, TAG_PAIRCODE, zero, sizeof zero));
    CHECK(store_put(st, TAG_OWNER, &owned, 1));
    CHECK(put_u32(st, TAG_OGEN, 1));
    unsigned e = erases, b = bytes_written;
    /* a year with an owner (5 years took 3 min of the suite under ASan): a connection every ~10 min (a flaky Wi-Fi),
     * each HELLO_ACK storing the window, the owner, the generation and the pairing base as the core does; a new gateway
     * leaf (the floor) every 60 days */
    Life out{};
    const uint32_t n = 365u * 144u;
    uint8_t base[24];
    std::memcpy(base, "https://pair.example.com", sizeof base);
    for (uint32_t i = 0; i < n; i++) {
        CHECK(put_u32(st, TAG_WINDOW, fleet_window(i, swing)));
        CHECK(store_put(st, TAG_OWNER, &owned, 1));
        CHECK(put_u32(st, TAG_OGEN, 1));
        CHECK(store_put(st, TAG_PAIRBASE, base, sizeof base));
        if (i % (60u * 144u) == 0) {
            uint8_t f[8] = {0};
            le32(f, 1800000000u + i * 600u);
            CHECK(store_put(st, TAG_FLOOR, f, sizeof f));
        }
    }
    out.compactions_owned = erases - e;
    out.bytes_owned = bytes_written - b;
    out.connections = n;
    st = boot();
    CHECK(key_is(st, KEY) && store_owned(st));
    return out;
}

void test_life()
{
    /* the fleet online swinging by half a day (2,000 to 3,000): the window stays in its band, and the year
     * write only the floor's leaves; swinging three times over (2,000 to 6,000), the window is written a few times a
     * day, and the compactions with an owner are counted */
    static const uint32_t swings[] = {1000u, 4000u};
    for (uint32_t swing : swings) {
        Life l = life(swing);
        std::printf("frota de 2000 a %u: 1 ano com dono, %u conexões: %u compactações, %u B gravados (%.4f B por "
                    "conexão)\n",
                    (unsigned)(2000u + swing), l.connections, l.compactions_owned, l.bytes_owned,
                    (double)l.bytes_owned / l.connections);
        if (swing == 1000u) {
            CHECK(l.compactions_owned == 0u);
            CHECK(l.bytes_owned < 2048u);
        } else {
            CHECK(l.compactions_owned <= 5u);
        }
    }
}

/* the owner keys an OWNER_KEY brought (F3 T4.10, P72 A1): the tag 8, added after boards were written */
void test_owner_keys()
{
    Store st;
    fresh(st, OWNER_OWNED);
    CHECK(put_u32(st, TAG_OGEN, 1792888046u));
    uint8_t floor[8] = {7, 7, 7, 7, 7, 7, 7, 7};
    CHECK(store_set(st, TAG_FLOOR, floor, 8));
    /* a log of the tags 1 to 7 only (a board of before): it reads as before, with no owner keys */
    st = boot();
    CHECK(!st.dirty && key_is(st, KEY));
    CHECK(store_get(st, TAG_OKEYS, nullptr, 0) == -1);
    uint8_t k[DEVUI_OWNER_KEYS_STORE_MAX], b[DEVUI_OWNER_KEYS_STORE_MAX];
    for (size_t i = 0; i < sizeof k; i++) {
        k[i] = (uint8_t)(i * 7u + 1u);
    }
    unsigned e = erases;
    CHECK(store_set(st, TAG_OKEYS, k, sizeof k)); /* 134 B, appended */
    CHECK(erases == e);
    st = boot();
    CHECK(!st.dirty && key_is(st, KEY));
    CHECK(store_get(st, TAG_OKEYS, b, sizeof b) == (int)sizeof k && std::memcmp(b, k, sizeof k) == 0);
    CHECK(store_get(st, TAG_OKEYS, b, 69) == -2); /* it does not fit: never half */
    uint32_t v = 0;
    CHECK(get_u32(st, TAG_OGEN, &v) == 4 && v == 1792888046u); /* the values before it are whole */
    /* one longer than the tag's: refused, nothing written */
    uint8_t big[DEVUI_OWNER_KEYS_STORE_MAX + 4u] = {0};
    unsigned w = writes;
    CHECK(!store_set(st, TAG_OKEYS, big, sizeof big));
    CHECK(writes == w);
    /* a shorter one (one key, 69 B) replaces it */
    CHECK(store_set(st, TAG_OKEYS, k, 69));
    st = boot();
    CHECK(store_get(st, TAG_OKEYS, b, sizeof b) == 69 && std::memcmp(b, k, 69) == 0);
    /* a compaction with every tag at its longest fits ST_IMAGE and keeps each one */
    uint8_t base[DEVUI_PAIR_BASE_MAX], codev[16];
    std::memset(base, 'b', sizeof base);
    std::memset(codev, 'c', sizeof codev);
    CHECK(store_set(st, TAG_PAIRBASE, base, sizeof base));
    CHECK(store_set(st, TAG_PAIRCODE, codev, sizeof codev));
    CHECK(put_u32(st, TAG_WINDOW, 30000u));
    CHECK(store_set(st, TAG_OKEYS, k, sizeof k));
    e = erases;
    uint8_t g[4] = {9, 0, 0, 0};
    CHECK(store_compact(st, TAG_OGEN, g, 4, nullptr));
    CHECK(erases == e + 1u);
    st = boot();
    CHECK(!st.dirty && key_is(st, KEY));
    CHECK(store_get(st, TAG_OKEYS, b, sizeof b) == (int)sizeof k && std::memcmp(b, k, sizeof k) == 0);
    CHECK(get_u32(st, TAG_OGEN, &v) == 4 && v == 9u);
    CHECK(store_get(st, TAG_PAIRBASE, base, sizeof base) == (int)sizeof base);
    /* the port's factory reset: the identity, the floor and the owner keys stay, the owner goes */
    CHECK(store_reset(st, false));
    st = boot();
    CHECK(key_is(st, KEY));
    CHECK(store_get(st, TAG_OWNER, b, 1) == -1 && store_get(st, TAG_OGEN, b, 4) == -1);
    CHECK(store_get(st, TAG_OKEYS, b, sizeof b) == (int)sizeof k && std::memcmp(b, k, sizeof k) == 0);
    uint8_t f8[8];
    CHECK(store_get(st, TAG_FLOOR, f8, sizeof f8) == 8 && std::memcmp(f8, floor, 8) == 0);
}

/* The firmware update's state (T43.2, the tags 9 to 15; 1.19.0, the floor's ring, 16): each at its longest fits a compaction with every other tag at
 * its longest; the factory reset keeps them with the floor (the anti-downgrade never goes back); and the writes of a
 * board with an owner that takes an OTA a week for a year: how many compactions (the one moment a power cut costs the
 * identity), printed. */
void test_fw_tags()
{
    struct {
        uint8_t tag, len;
    } const fw[] = {{TAG_FW_FLOOR, 4}, {TAG_FW_RUN, 36}, {TAG_FW_LAST, 7}, {TAG_FW_BRAKE, 6},
                    {TAG_FW_DOING, 4}, {TAG_FW_PEND, 40}, {TAG_FW_NORB, 1},
                    {TAG_FW_FLRING, 37}};
    Store st;
    uint8_t v[64], b[64];
    fresh(st, OWNER_OWNED);
    for (auto &t : fw) {
        CHECK(tag_max(t.tag) == t.len);
        std::memset(v, t.tag, sizeof v);
        CHECK(store_set(st, t.tag, v, t.len));
        CHECK(!store_set(st, t.tag, v, (uint8_t)(t.len + 1u))); /* longer than the engine's record: refused */
    }
    /* every tag at its longest, then a compaction: ST_IMAGE holds them all */
    uint8_t base[DEVUI_PAIR_BASE_MAX], keys[DEVUI_OWNER_KEYS_STORE_MAX], codev[16], fl[8] = {1};
    std::memset(base, 'b', sizeof base);
    std::memset(keys, 'k', sizeof keys);
    std::memset(codev, 'c', sizeof codev);
    CHECK(store_set(st, TAG_PAIRBASE, base, sizeof base));
    CHECK(store_set(st, TAG_OKEYS, keys, sizeof keys));
    CHECK(store_set(st, TAG_PAIRCODE, codev, sizeof codev));
    CHECK(store_set(st, TAG_FLOOR, fl, sizeof fl));
    CHECK(put_u32(st, TAG_WINDOW, 30000u));
    CHECK(put_u32(st, TAG_OGEN, 3u));
    uint8_t pk[PRODUCT_MARK_LEN] = {'p', 'k', 'e', 'y', 1, 2, 3, 4}, pkb[PRODUCT_MARK_LEN];
    CHECK(store_set(st, TAG_PKEY, pk, sizeof pk)); /* the product's mark (1.24.0) */
    uint8_t rst[DEVUI_RESET_STORE_LEN] = {2, 9, 8, 7, 6};
    CHECK(tag_max(TAG_RESET) == sizeof rst && store_set(st, TAG_RESET, rst, sizeof rst));
    uint8_t g[4] = {4, 0, 0, 0};
    CHECK(store_compact(st, TAG_OGEN, g, 4, nullptr));
    st = boot();
    CHECK(!st.dirty && key_is(st, KEY));
    CHECK(store_get(st, TAG_PKEY, pkb, sizeof pkb) == (int)sizeof pk && std::memcmp(pkb, pk, sizeof pk) == 0);
    for (auto &t : fw) {
        std::memset(v, t.tag, sizeof v);
        CHECK(store_get(st, t.tag, b, sizeof b) == t.len && std::memcmp(b, v, t.len) == 0);
    }
    /* the factory reset with a new identity (another product's firmware): the key goes, the OTA's state stays */
    CHECK(store_reset(st, true));
    st = boot();
    CHECK(store_get(st, TAG_KEY, nullptr, 0) == -1);
    for (auto &t : fw) {
        std::memset(v, t.tag, sizeof v);
        CHECK(store_get(st, t.tag, b, sizeof b) == t.len && std::memcmp(b, v, t.len) == 0);
    }
    /* a year of an OTA a week on a board with an owner: the engine's writes of a successful OTA (devui_ota_engine.c:
     * accept, promote, confirm), with what changes in each */
    fresh(st, OWNER_OWNED);
    unsigned e0 = erases, w0 = bytes_written;
    for (uint32_t r = 1; r <= 52; r++) {
        uint8_t rel[4] = {(uint8_t)r, (uint8_t)(r >> 8), 0, 0}, zero[40] = {0}, rec[40];
        std::memset(rec, (int)r, sizeof rec);
        std::memcpy(rec, rel, 4);
        CHECK(store_set(st, TAG_FW_DOING, rel, 4));   /* accept: the mark */
        CHECK(store_set(st, TAG_FW_LAST, zero, 7));   /* accept: the FW_LAST cleared */
        CHECK(store_set(st, TAG_FW_PEND, rec, 40));   /* promote */
        CHECK(store_set(st, TAG_FW_DOING, zero, 4));
        rec[4] = 4;
        CHECK(store_set(st, TAG_FW_LAST, rec, 7));    /* pronta */
        CHECK(store_set(st, TAG_FW_FLOOR, rel, 4));   /* confirm */
        CHECK(store_set(st, TAG_FW_RUN, rec, 36));
        CHECK(store_set(st, TAG_FW_FLRING, rec, 37)); /* the floor's ring (1.19.0) */
        rec[4] = 5;
        CHECK(store_set(st, TAG_FW_LAST, rec, 7));    /* aplicada */
        CHECK(store_set(st, TAG_FW_PEND, zero, 40));
        CHECK(key_is(st, KEY));
    }
    st = boot();
    CHECK(!st.dirty && key_is(st, KEY));
    unsigned comp = erases - e0;
    std::printf("OTA no ESP8266: 52 OTAs com dono: %u compactações, %u B gravados (%u B por OTA)\n", comp,
                bytes_written - w0, (bytes_written - w0) / 52u);
    CHECK(comp <= 4u);
}

/* The mark of the firmware's product (1.24.0, the board flashed with another product's firmware): product_check as
 * devui_start runs it, at each boot. */
void test_product_mark()
{
    const uint8_t A[PRODUCT_MARK_LEN] = {0xA1, 2, 3, 4, 5, 6, 7, 8}, B[PRODUCT_MARK_LEN] = {0xB2, 2, 3, 4, 5, 6, 7, 8};
    uint8_t b[PRODUCT_MARK_LEN];
    Store st;
    CHECK(tag_max(TAG_PKEY) == PRODUCT_MARK_LEN && TAG_PKEY == 17u);
    /* a log of before (an SDK without the mark, with an owner): the first boot stores it, and only it */
    fresh(st, OWNER_OWNED);
    CHECK(put_u32(st, TAG_OGEN, 5u));
    st = boot();
    CHECK(store_get(st, TAG_PKEY, b, sizeof b) == -1);
    unsigned e = erases, w = writes;
    CHECK(product_check(st, A, false) == MARK_STORED);
    CHECK(erases == e && writes == w + 1u); /* appended */
    st = boot();
    uint32_t v = 0;
    CHECK(!st.dirty && key_is(st, KEY) && store_owned(st) && get_u32(st, TAG_OGEN, &v) == 4 && v == 5u);
    CHECK(store_get(st, TAG_PKEY, b, sizeof b) == (int)PRODUCT_MARK_LEN && std::memcmp(b, A, sizeof b) == 0);
    /* the same firmware, boot after boot: nothing written */
    w = writes;
    for (int i = 0; i < 3; i++) {
        st = boot();
        CHECK(product_check(st, A, false) == MARK_SAME);
    }
    CHECK(writes == w);
    /* another product's firmware: the reset is asked, and nothing is written (the old mark stays until the reset) */
    st = boot();
    CHECK(product_check(st, B, false) == MARK_RESET);
    CHECK(writes == w && erases == e);
    st = boot();
    CHECK(product_check(st, B, false) == MARK_RESET); /* a reset that never came: asked again at the next boot */
    CHECK(store_get(st, TAG_PKEY, b, sizeof b) == (int)PRODUCT_MARK_LEN && std::memcmp(b, A, sizeof b) == 0);
    CHECK(key_is(st, KEY) && store_owned(st));
    /* the port's first reset, with the owner still to leave the cloud: the key and the old mark stay, so every boot
     * until the cloud confirms asks again; the control is the same firmware as before the reset, which asks nothing */
    CHECK(store_reset(st, false));
    st = boot();
    CHECK(key_is(st, KEY) && !store_owned(st));
    CHECK(product_check(st, B, false) == MARK_RESET && product_check(st, A, false) == MARK_SAME);
    /* the second, once confirmed: the key goes, then the running firmware's mark is stored */
    CHECK(store_reset(st, true));
    st = boot();
    CHECK(store_get(st, TAG_KEY, nullptr, 0) == -1);
    CHECK(product_check(st, B, false) == MARK_RESET); /* a power cut here: another new key, never the old one */
    CHECK(store_set(st, TAG_PKEY, B, sizeof B));
    st = boot();
    CHECK(product_check(st, B, false) == MARK_SAME);
    /* keep_on_product_change: the new mark as it is, the identity and the owner stay */
    fresh(st, OWNER_OWNED);
    CHECK(product_check(st, A, true) == MARK_STORED);
    CHECK(product_check(st, B, true) == MARK_KEPT);
    st = boot();
    CHECK(key_is(st, KEY) && store_owned(st));
    CHECK(store_get(st, TAG_PKEY, b, sizeof b) == (int)PRODUCT_MARK_LEN && std::memcmp(b, B, sizeof b) == 0);
    CHECK(product_check(st, B, false) == MARK_SAME);
    /* the flash that does not take the mark: said, never a reset */
    fresh(st, 0);
    budget = 0;
    CHECK(product_check(st, A, false) == MARK_FAILED);
    st = boot();
    /* a compaction keeps it, with every other value */
    CHECK(product_check(st, A, false) == MARK_STORED); /* the next boot: no mark, stored */
    uint8_t g[4] = {1, 0, 0, 0};
    CHECK(store_compact(st, TAG_OGEN, g, 4, nullptr));
    st = boot();
    CHECK(!st.dirty && key_is(st, KEY));
    CHECK(store_get(st, TAG_PKEY, b, sizeof b) == (int)PRODUCT_MARK_LEN && std::memcmp(b, A, sizeof b) == 0);
}

/* The core's storage over the log, as the port's s_load and s_store */
Store *core_st;

uint8_t core_tag(const char *key)
{
    return std::strcmp(key, DEVUI_STORE_RESET_KEY) == 0       ? TAG_RESET
           : std::strcmp(key, DEVUI_STORE_OWNER_KEY) == 0     ? TAG_OWNER
           : std::strcmp(key, DEVUI_STORE_OWNER_GEN_KEY) == 0 ? TAG_OGEN
                                                              : 0u;
}

int core_load(void *, const char *key, void *buf, size_t *len)
{
    int n = store_get(*core_st, core_tag(key), (uint8_t *)buf, *len);
    if (n < 0) {
        return DEVUI_ERR_NOT_FOUND;
    }
    *len = (size_t)n;
    return DEVUI_OK;
}

int core_store(void *, const char *key, const void *buf, size_t len)
{
    return store_put(*core_st, core_tag(key), (const uint8_t *)buf, (uint8_t)len) ? DEVUI_OK : DEVUI_ERR;
}

/* The factory reset over the log (spec §6.4), in the port's order, with the power cut after each step: the identity
 * stays, the owner never comes back, and the notice to the cloud waits for the next connection. */
void test_reset_owed()
{
    const devui_storage_t cs = {core_load, core_store, nullptr};
    Store st;
    uint32_t v = 0;
    uint8_t r[DEVUI_RESET_STORE_LEN];
    core_st = &st;
    for (int cut = 0; cut < 3; cut++) {
        fresh(st, OWNER_OWNED);
        CHECK(put_u32(st, TAG_OGEN, 1792888046u));
        CHECK(devui_reset_begin(&cs, 0u) == DEVUI_RESET_OWED);
        if (cut > 0) {
            CHECK(store_reset(st, false));
        }
        if (cut > 1) {
            CHECK(devui_reset_end(&cs) == DEVUI_OK);
        }
        st = boot(); /* the power cut */
        CHECK(devui_reset_unfinished(&cs) == (cut < 2 ? DEVUI_RESET_OWED : DEVUI_RESET_NONE));
        if (cut < 2) { /* devui_start, before it reads the key */
            CHECK(store_reset(st, false));
            CHECK(devui_reset_end(&cs) == DEVUI_OK);
            st = boot();
        }
        CHECK(devui_reset_unfinished(&cs) == DEVUI_RESET_NONE);
        CHECK(key_is(st, KEY) && !store_owned(st) && get_u32(st, TAG_OGEN, &v) == -1);
        CHECK(store_get(st, TAG_RESET, r, sizeof r) == (int)sizeof r && devui_get_u32(r + 1) == 1792888046u);
    }
    /* a new identity: nothing of the notice is left for it */
    CHECK(devui_reset_begin(&cs, DEVUI_RESET_PRODUCT) == DEVUI_RESET_NEW_KEY);
    st = boot();
    CHECK(devui_reset_unfinished(&cs) == DEVUI_RESET_NEW_KEY);
    CHECK(store_reset(st, true));
    CHECK(devui_reset_end(&cs) == DEVUI_OK);
    st = boot();
    CHECK(store_get(st, TAG_KEY, nullptr, 0) == -1 && devui_reset_unfinished(&cs) == DEVUI_RESET_NONE);
    CHECK(store_get(st, TAG_RESET, r, sizeof r) == (int)sizeof r && r[0] == 0 && devui_get_u32(r + 1) == 0u);
}

/* The factory reset that keeps the identity, with the power cut at each byte it writes: the key is never lost, and the
 * reset either never began (the owner is still there) or ends at the next boot. It compacts only with no room. */
void test_reset_cut_anywhere()
{
    const devui_storage_t cs = {core_load, core_store, nullptr};
    uint8_t floor[8] = {1, 2, 3, 4, 5, 6, 7, 8}, base[40], r[DEVUI_RESET_STORE_LEN];
    Store st;
    core_st = &st;
    std::memset(base, 'u', sizeof base);
    for (uint32_t fill : {0u, ST_SIZE / 2u + 200u}) { /* and with the log past half, where the limbo compacts */
        unsigned not_begun = 0, resumed = 0;
        bool whole = false;
        for (long cut = 0; !whole; cut++) {
            fresh(st, OWNER_OWNED);
            CHECK(store_set(st, TAG_FLOOR, floor, 8) && store_set(st, TAG_PAIRBASE, base, sizeof base) && code(st, 7));
            for (uint32_t g = 1; st.end < fill; g++) {
                CHECK(put_u32(st, TAG_OGEN, g));
            }
            CHECK(put_u32(st, TAG_OGEN, 1792888046u) && put_u32(st, TAG_WINDOW, 30000u));
            unsigned e = erases;
            budget = cut;
            bool ok = devui_reset_begin(&cs, 0u) == DEVUI_RESET_OWED && store_reset(st, false) &&
                      devui_reset_end(&cs) == DEVUI_OK;
            whole = ok && !power_off;
            if (whole) {
                CHECK(erases == e); /* nothing was erased: no moment without the key */
            }
            st = boot();
            CHECK(key_is(st, KEY));
            if (store_owned(st) && devui_reset_unfinished(&cs) == DEVUI_RESET_NONE) {
                CHECK(!whole);
                not_begun++;
                continue;
            }
            if (devui_reset_unfinished(&cs) != DEVUI_RESET_NONE) {
                resumed++;
                CHECK(store_reset(st, false) && devui_reset_end(&cs) == DEVUI_OK);
                st = boot();
            }
            CHECK(devui_reset_unfinished(&cs) == DEVUI_RESET_NONE && key_is(st, KEY) && !store_owned(st));
            for (uint8_t tag : {TAG_OWNER, TAG_OGEN, TAG_PAIRCODE, TAG_PAIRBASE, TAG_WINDOW}) {
                CHECK(store_get(st, tag, base, sizeof base) == -1);
            }
            std::memset(base, 'u', sizeof base);
            CHECK(store_get(st, TAG_RESET, r, sizeof r) == (int)sizeof r && devui_get_u32(r + 1) == 1792888046u);
            uint8_t f[8];
            CHECK(store_get(st, TAG_FLOOR, f, sizeof f) == 8 && std::memcmp(f, floor, 8) == 0);
        }
        CHECK(not_begun > 0 && resumed > 0); /* the cuts reached both */
    }
    /* the empty values: gone at a compaction, and one stored where there is none writes nothing */
    unsigned w = writes;
    CHECK(store_set(st, TAG_OGEN, nullptr, 0) && writes == w);
    uint8_t g[4] = {1, 0, 0, 0};
    CHECK(store_compact(st, TAG_WINDOW, g, 4, nullptr));
    st = boot();
    CHECK(key_is(st, KEY) && !st.dirty);
    CHECK(st.end == 4u + (4u + 32u) + (4u + 4u) + (4u + 8u) + (4u + 8u)); /* key, window, floor, reset */
    /* no room for them: it compacts, as before */
    fresh(st, OWNER_OWNED);
    for (uint32_t g2 = 1; st.end + 8u <= ST_LOG_END; g2++) {
        CHECK(put_u32(st, TAG_OGEN, g2));
    }
    unsigned e = erases;
    CHECK(store_reset(st, false) && erases == e + 1u);
    st = boot();
    CHECK(key_is(st, KEY) && !store_owned(st));
}

/* --- the preferences ------------------------------------------------------------------------------------------------ */

/* The log as a firmware before 1.32.2 reads it: up to the sector's end; the records, and whether it is whole */
int old_reads(bool *whole)
{
    uint32_t off = 4;
    int n = 0;
    *whole = true;
    while (off + 4 <= ST_SIZE) {
        const uint8_t *h = sector + off;
        if (h[0] == 0xFF && h[1] == 0xFF && h[2] == 0xFF && h[3] == 0xFF) {
            return n;
        }
        if (h[0] == 0 || h[0] > ST_TAGS || h[1] > tag_max(h[0]) || off + 4 + padded(h[1]) > ST_SIZE ||
            crc16(crc16(0xFFFFu, h, 2), h + 4, h[1]) != (uint16_t)(h[2] | h[3] << 8)) {
            *whole = false;
            return n;
        }
        n++;
        off += 4 + padded(h[1]);
    }
    return n;
}

const uint8_t PREFS_A[] = "\x11" "America/Sao_Paulo" "\x05" "<-03>3" "\x05" "pt-BR";
const uint8_t PREFS_B[] = "\x0d" "Europe/Lisbon" "\x15" "WET0WEST,M3.5.0/1,M10" "\x05" "pt-PT";
constexpr uint8_t LEN_A = sizeof PREFS_A - 1u, LEN_B = sizeof PREFS_B - 1u;
const uint8_t NONE = 0;

bool prefs_are(Store &st, const uint8_t *v, uint8_t len)
{
    uint8_t b[DEVUI_PREFS_STORE_MAX];
    return prefs_get(st, b, sizeof b) == len && std::memcmp(b, v, len) == 0;
}

bool prefs_none(Store &st)
{
    uint8_t b[DEVUI_PREFS_STORE_MAX];
    return prefs_get(st, b, sizeof b) == -1;
}

bool on_chip(const char *text)
{
    size_t n = std::strlen(text);
    for (uint32_t i = 0; i + n <= ST_SIZE; i++) {
        if (std::memcmp(sector + i, text, n) == 0) {
            return true;
        }
    }
    return false;
}

void test_prefs()
{
    Store st{};
    bool whole = false;
    fresh(st, OWNER_OWNED);
    CHECK(prefs_none(st));
    int records = old_reads(&whole);
    CHECK(whole && records > 0);
    CHECK(prefs_set(st, PREFS_A, LEN_A));
    st = boot();
    CHECK(prefs_are(st, PREFS_A, LEN_A) && key_is(st, KEY) && !st.dirty);
    unsigned w = writes;
    CHECK(prefs_set(st, PREFS_A, LEN_A) && writes == w); /* at every connection: nothing written */
    CHECK(prefs_set(st, PREFS_B, LEN_B));
    st = boot();
    CHECK(prefs_are(st, PREFS_B, LEN_B));
    uint8_t small[8];
    CHECK(prefs_get(st, small, sizeof small) == -2);
    /* a firmware of before: the same log, and what is written after them is read by both */
    CHECK(old_reads(&whole) == records && whole);
    uint8_t pend[40] = {7};
    CHECK(store_set(st, TAG_FW_PEND, pend, sizeof pend));
    CHECK(old_reads(&whole) == records + 1 && whole);
    /* the limbo: none, and nothing of them left in the chip; the log stays */
    unsigned e = erases;
    CHECK(prefs_set(st, &NONE, 1) && erases == e);
    st = boot();
    CHECK(prefs_none(st) && key_is(st, KEY) && !on_chip("Sao_Paulo") && !on_chip("Lisbon"));
    w = writes;
    CHECK(prefs_set(st, &NONE, 1) && writes == w); /* wiped already */
    CHECK(prefs_set(st, PREFS_A, LEN_A) && prefs_are(st, PREFS_A, LEN_A)); /* the next owner's, after the zeros */
    /* the longest, until there is no room: then none, never the ones of before */
    uint8_t big[DEVUI_PREFS_STORE_MAX];
    std::memset(big, 'x', sizeof big);
    int kept = 0;
    for (uint8_t i = 1; i < 9; i++) {
        big[0] = i;
        bool ok = prefs_set(st, big, sizeof big);
        CHECK(ok ? prefs_are(st, big, sizeof big) : prefs_none(st));
        kept += ok;
    }
    CHECK(kept >= 1 && erases == e && key_is(st, KEY)); /* with an owner, no compaction for them */
    CHECK(old_reads(&whole) == records + 1 && whole);
    /* the owner goes, and the limbo gives the room back */
    uint8_t limbo = 1;
    CHECK(store_set(st, TAG_OWNER, &limbo, 1) && prefs_set(st, &NONE, 1) && erases == e + 1u);
    CHECK(prefs_set(st, PREFS_A, LEN_A));
    st = boot();
    CHECK(prefs_are(st, PREFS_A, LEN_A) && key_is(st, KEY));
    /* the factory reset, with the key and with a new one */
    CHECK(store_reset(st, false));
    st = boot();
    CHECK(prefs_none(st) && key_is(st, KEY) && !on_chip("Sao_Paulo"));
    CHECK(prefs_set(st, PREFS_A, LEN_A) && store_reset(st, true));
    st = boot();
    CHECK(prefs_none(st) && !on_chip("Sao_Paulo"));
}

/* The log and the preferences side by side: the full log stops a free word before them; and one of a firmware of before,
 * that went past that point, stays as it is, with no compaction and no preferences. */
void test_prefs_and_a_full_log()
{
    Store st{};
    bool whole = false;
    fresh(st, OWNER_OWNED);
    CHECK(prefs_set(st, PREFS_A, LEN_A));
    uint32_t g = 1, v = 0;
    for (; st.end + 8u <= ST_LOG_END; g++) {
        CHECK(put_u32(st, TAG_OGEN, g));
    }
    st = boot();
    CHECK(prefs_are(st, PREFS_A, LEN_A) && !st.dirty && st.end <= ST_LOG_END && get_u32(st, TAG_OGEN, &v) == 4 && v == g - 1u);
    /* a firmware of before goes on over them: its record is lost once, and everything before it is whole */
    st.end = ST_PREFS - 4u;
    uint32_t rec[2];
    le32((uint8_t *)rec + 4, 0xABCDEF01u);
    (void)f_write(st.end, rec, seal((uint8_t *)rec, TAG_OGEN, 4));
    st = boot();
    CHECK(key_is(st, KEY) && get_u32(st, TAG_OGEN, &v) == 4 && v == g - 1u);
    CHECK(put_u32(st, TAG_OGEN, g)); /* compacts */
    st = boot();
    CHECK(!st.dirty && key_is(st, KEY) && prefs_none(st) && prefs_set(st, PREFS_A, LEN_A));
    /* the log of before, already past that point */
    fresh(st, OWNER_OWNED);
    for (g = 1; st.end + 8u <= ST_PREFS + 100u; g++) {
        le32((uint8_t *)rec + 4, g);
        uint32_t n = seal((uint8_t *)rec, TAG_OGEN, 4);
        CHECK(f_write(st.end, rec, n));
        st.end += n;
    }
    st = boot();
    unsigned e = erases;
    uint32_t end = st.end;
    CHECK(end > ST_LOG_END && prefs_none(st) && !prefs_set(st, PREFS_A, LEN_A) && prefs_set(st, &NONE, 1));
    CHECK(put_u32(st, TAG_OGEN, g) && erases == e && st.end == end + 8u);
    CHECK(store_reset(st, false) && erases == e);
    st = boot();
    CHECK(key_is(st, KEY) && !store_owned(st) && !st.dirty);
    (void)old_reads(&whole);
    CHECK(whole);
}

/* The power cut at any byte of a store, of a change and of a wipe */
void test_prefs_cut_anywhere()
{
    for (int step = 0; step < 3; step++) {
        for (long cut = 0;; cut++) {
            Store st{};
            fresh(st, OWNER_OWNED);
            if (step > 0) {
                CHECK(prefs_set(st, PREFS_A, LEN_A));
            }
            budget = cut;
            power_off = false;
            bool done = step == 2 ? prefs_set(st, &NONE, 1) : prefs_set(st, step == 0 ? PREFS_A : PREFS_B, step == 0 ? LEN_A : LEN_B);
            done = done && !power_off;
            st = boot();
            bool whole = false;
            (void)old_reads(&whole);
            CHECK(whole && key_is(st, KEY) && store_owned(st) && !st.dirty);
            if (step == 0) {
                CHECK(done ? prefs_are(st, PREFS_A, LEN_A) : prefs_none(st) || prefs_are(st, PREFS_A, LEN_A));
            } else if (step == 1) {
                CHECK(done ? prefs_are(st, PREFS_B, LEN_B) : prefs_are(st, PREFS_A, LEN_A) || prefs_are(st, PREFS_B, LEN_B));
            } else {
                CHECK(done ? prefs_none(st) : prefs_none(st) || prefs_are(st, PREFS_A, LEN_A));
                CHECK(prefs_set(st, &NONE, 1)); /* the core asks again at the next boot */
                st = boot();
                CHECK(prefs_none(st) && !on_chip("Sao_Paulo"));
            }
            /* and the next ones are kept, or there are none: never a mix */
            CHECK(prefs_set(st, PREFS_B, LEN_B) ? prefs_are(st, PREFS_B, LEN_B) : prefs_none(st));
            if (done) {
                break;
            }
        }
    }
}

} // namespace

int main()
{
    test_log();
    test_cut_record();
    test_cut_compaction();
    test_factory_reset();
    test_owner_keys();
    test_fw_tags();
    test_product_mark();
    test_reset_owed();
    test_reset_cut_anywhere();
    test_limbo_compacts_at_half();
    test_window();
    test_life();
    test_prefs();
    test_prefs_and_a_full_log();
    test_prefs_cut_anywhere();
    if (failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::printf("ok\n");
    return 0;
}
