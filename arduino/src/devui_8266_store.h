#ifndef DEVUI_8266_STORE_H
#define DEVUI_8266_STORE_H

/* The storage of the ESP8266 port (devui_esp8266.cpp, F2): the key, the clock floor and the SDK's few values, in a log
 * in one sector of 4 KB of its own (the port says which sector, and why). Apart from the port so the PC runs it against
 * a NOR flash of its own (tests/arduino/test_store8266.cpp): the port gives the three functions of StoreFlash, and
 * nothing here touches the chip.
 *
 * The log: a header (magic), then records of 4 B (tag, length, CRC-16 of tag, length and data) and the data, padded to
 * 4 B; a value is its last record. A store appends (a NOR flash turns 1 into 0 without an erase) unless the value is
 * the same; a full sector is compacted (erased and written again with the last values, the magic last). A record cut
 * by a reset fails its CRC: the walk stops there, and the next store compacts. An empty value reads as none (what a
 * factory reset appends: store_reset), and a compaction leaves it out.
 *
 * The one risk of a single sector: a reset in the middle of a compaction (the erase, ~50 ms) loses it all, and the
 * board makes a new key at the next start, a new identity. Two rules keep the compactions of a board with an owner,
 * the ones that would cost a pairing, rare (the F2 review of 18/10):
 *   - while the board has no owner (the limbo, where a pairing code is stored every 10 min), the log is compacted as
 *     soon as it passes half the sector, so a board leaves the limbo with half of it free;
 *   - RECONNECT_WINDOW_MS, which the core stores at every HELLO_ACK and the gateway may announce different at each one
 *     (fleet / rate, spec §10), is written only when it moved out of [stored / 2, stored * 5 / 4]: after a restart the
 *     first attempt spreads over at most twice the window, or 4/5 of it, instead of exactly it.
 * And the factory reset that keeps the identity appends instead of compacting (store_reset), as the core's notice of it
 * (TAG_RESET) does even past half. A compaction of the limbo after it is still that risk, for a board whose product
 * knows it by its device_id (pre-registered): cut in its ~50 ms, the board is a new one for the product.
 * With both rules, a board with an owner writes nothing at a connection that changed nothing; the floor (a new gateway leaf)
 * and a change of owner are what remains.
 *
 * The owner account's preferences (1.32.2) are not in the log: they have the sector's last 512 B, a small log of their
 * own (prefs_*, below), and the log ends before it. A tag of theirs would be, to a firmware of before, a record cut by
 * a reset: a board that went back to it would lose what came after, the update's state included. There, that firmware
 * reads its log whole and does not see them; if its log grows into them, one record fails its CRC, once. A compaction
 * erases them, and the next connection after a boot brings them again: kept, they would cost the compaction's stack
 * 170 B more. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "devui/devui_conn.h"       /* DEVUI_PAIR_BASE_MAX */
#include "devui/devui_ota_engine.h" /* DEVUI_OTA_LEN_FLRING */

namespace devui8266 {

/* The sector, by offsets in it: off and n multiples of 4, buf aligned to 4; false when the chip refused. */
struct StoreFlash {
    bool (*read)(uint32_t off, void *buf, size_t n);
    bool (*write)(uint32_t off, const void *buf, size_t n);
    bool (*erase)();
};

constexpr uint32_t ST_MAGIC = 0x31535742u; /* "BWS1" */
constexpr uint32_t ST_SIZE = 4096u;
constexpr uint32_t ST_CHUNK = 32u; /* the reads of a value, a piece at a time (aligned, on the stack) */
constexpr uint8_t ST_TAGS = 18u;
constexpr uint32_t ST_PREFS = ST_SIZE - 512u;   /* the preferences' part */
constexpr uint32_t ST_LOG_END = ST_PREFS - 4u;  /* the log ends here: a free word always stops its walk before them */
constexpr uint8_t PREFS_MARK = 0x50u;           /* a record of preferences, as the log's with this tag; 0: wiped */
/* the tags: what the port keeps under each key of the core (devui_conn.h) */
constexpr uint8_t TAG_KEY = 1u;      /* the P-256 key, 32 B */
constexpr uint8_t TAG_WINDOW = 2u;   /* DEVUI_STORE_WINDOW_KEY, u32 little-endian */
constexpr uint8_t TAG_OWNER = 3u;    /* DEVUI_STORE_OWNER_KEY: 1 the limbo, 2 an owner */
constexpr uint8_t TAG_OGEN = 4u;     /* DEVUI_STORE_OWNER_GEN_KEY */
constexpr uint8_t TAG_PAIRCODE = 5u; /* DEVUI_STORE_PAIR_CODE_KEY */
constexpr uint8_t TAG_FLOOR = 6u;    /* DEVUI_STORE_FLOOR_KEY, i64 */
constexpr uint8_t TAG_PAIRBASE = 7u; /* DEVUI_STORE_PAIR_BASE_KEY */
/* DEVUI_STORE_OWNER_KEYS_KEY (F3 T4.10, P72 A1): the sequence and 1 or 2 owner keys an OWNER_KEY brought, 69 or 134 B.
 * A tag added after the boards were written: a log of the tags 1 to 7 reads as before (none of it), and the record
 * only exists once an OWNER_KEY was accepted. A firmware before it reads the record as one cut by a reset (a tag above
 * its ST_TAGS): it keeps every value before it and compacts at its next store, dropping it and what came after. */
constexpr uint8_t TAG_OKEYS = 8u;
/* The firmware update's (devui_ota, T43.2): the engine's keys (devui_ota_engine.h, DEVUI_OTA_KEY_*), one tag each.
 * Added after the boards were written, as TAG_OKEYS: an older log reads as before, and they exist only once an offer was
 * taken. A firmware before them (a board flashed back by cable) reads the first as cut by a reset: it keeps every value
 * before it (the key among them, written at the birth) and drops these at its next store. The factory reset keeps them
 * (devui_reset_keeps_key: the floor never goes back). About 200 B a successful OTA, appended: a board with an owner
 * compacts once every twenty OTAs or so. */
constexpr uint8_t TAG_FW_FLOOR = 9u;  /* DEVUI_OTA_KEY_FLOOR, 4 B */
constexpr uint8_t TAG_FW_RUN = 10u;   /* DEVUI_OTA_KEY_RUN, 36 B */
constexpr uint8_t TAG_FW_LAST = 11u;  /* DEVUI_OTA_KEY_LAST, 7 B */
constexpr uint8_t TAG_FW_BRAKE = 12u; /* DEVUI_OTA_KEY_BRAKE, 6 B */
constexpr uint8_t TAG_FW_DOING = 13u; /* DEVUI_OTA_KEY_DOING, 4 B */
constexpr uint8_t TAG_FW_PEND = 14u;  /* DEVUI_OTA_KEY_PEND, 40 B */
constexpr uint8_t TAG_FW_NORB = 15u;  /* DEVUI_OTA_KEY_NORB, 1 B */
/* The floor's ring (1.19.0, DEVUI_OTA_KEY_FLRING): added after, as the others. A firmware before it reads it as cut by a
 * reset and drops it at its next store, with what came after it; the floor (tag 9) written before it stays */
constexpr uint8_t TAG_FW_FLRING = 16u; /* DEVUI_OTA_KEY_FLRING, 37 B */
/* The mark of the firmware's product (1.24.0, the board flashed with another product's firmware, as the ESP32's
 * devui.pkey): the first 8 B of the SHA-256 of project_key ("" with none). The port's own, no key of the core. Added
 * after, as the others: a firmware before it reads it as cut by a reset and drops it at its next store, with what came
 * after it; such a firmware does not look at it anyway, and the next one with it only stores it again (product_check:
 * no mark, no reset). The factory reset keeps it, as the key: another product's firmware flashed after a reset is still
 * another product's; the port stores the new one once the key was changed. */
constexpr uint8_t TAG_PKEY = 17u;
constexpr uint8_t PRODUCT_MARK_LEN = 8u;
/* DEVUI_STORE_RESET_KEY: the factory reset the cloud has not confirmed (devui_reset_begin, spec §6.4). Added after, as
 * the others; written by the first reset only. A firmware before it (a board flashed back) drops it, and with it the
 * notice: such a firmware does not tell the cloud of a reset with no internet either. */
constexpr uint8_t TAG_RESET = 18u;
constexpr uint8_t OWNER_OWNED = 2u;  /* DEVUI_STORE_OWNER_KEY's value with an owner (devui_conn.h) */
static_assert(DEVUI_PAIR_BASE_MAX <= 252u && DEVUI_PAIR_BASE_MAX % 4u == 0u, "a record's length is one byte, padded");
static_assert(DEVUI_OWNER_KEYS_STORE_MAX <= 252u, "a record's length is one byte");
/* the longest value of any tag, padded: the buffer of an appended record */
constexpr uint32_t ST_VALUE_MAX = DEVUI_PAIR_BASE_MAX > ((DEVUI_OWNER_KEYS_STORE_MAX + 3u) & ~3u)
                                      ? DEVUI_PAIR_BASE_MAX
                                      : ((DEVUI_OWNER_KEYS_STORE_MAX + 3u) & ~3u);

/* The largest value of each tag (tag n at n - 1) */
inline uint8_t tag_max(uint8_t tag)
{
    static const uint8_t MAX[ST_TAGS] = {32u, 4u, 1u, 4u, 16u, 8u, (uint8_t)DEVUI_PAIR_BASE_MAX,
                                         (uint8_t)DEVUI_OWNER_KEYS_STORE_MAX, 4u, 36u, 7u, 6u, 4u, 40u, 1u,
                                         (uint8_t)DEVUI_OTA_LEN_FLRING, PRODUCT_MARK_LEN, (uint8_t)DEVUI_RESET_STORE_LEN};
    return tag >= 1u && tag <= ST_TAGS ? MAX[tag - 1u] : 0u;
}

inline uint32_t padded(uint32_t len)
{
    return (len + 3u) & ~3u;
}

/* the largest log of one value per tag: the header, and 4 B + the value padded to 4 for each */
constexpr uint32_t ST_IMAGE = 4u + (4u + 32u) + (4u + 4u) + (4u + 4u) + (4u + 4u) + (4u + 16u) + (4u + 8u) +
                               (4u + DEVUI_PAIR_BASE_MAX) + (4u + ((DEVUI_OWNER_KEYS_STORE_MAX + 3u) & ~3u)) +
                               (4u + 4u) + (4u + 36u) + (4u + 8u) + (4u + 8u) + (4u + 4u) + (4u + 40u) + (4u + 4u) +
                               (4u + ((DEVUI_OTA_LEN_FLRING + 3u) & ~3u)) + (4u + PRODUCT_MARK_LEN) +
                               (4u + ((DEVUI_RESET_STORE_LEN + 3u) & ~3u));

static_assert(ST_IMAGE <= ST_LOG_END, "a compacted log fits before the preferences");
static_assert(DEVUI_PREFS_STORE_MAX <= 252u, "a record's length is one byte");

struct Store {
    const StoreFlash *fl;
    uint32_t end; /* where the next record goes */
    bool dirty;   /* the log is not clean to append to: never written by the SDK, or a record cut by a reset */
    bool open;
};

inline uint16_t crc16(uint16_t crc, const uint8_t *p, size_t n) /* CRC-16/CCITT-FALSE */
{
    while (n-- > 0) {
        crc = (uint16_t)(crc ^ (uint16_t)(*p++ << 8));
        for (int i = 0; i < 8; i++) {
            crc = (uint16_t)((crc & 0x8000u) != 0 ? (uint16_t)(crc << 1) ^ 0x1021u : (uint16_t)(crc << 1));
        }
    }
    return crc;
}

/* The CRC of a value in the flash, a chunk at a time; false when the flash did not read. */
inline bool value_crc(const Store &st, uint32_t off, uint32_t len, uint16_t *crc)
{
    uint32_t chunk[ST_CHUNK / 4];
    for (uint32_t i = 0; i < len; i += ST_CHUNK) {
        uint32_t k = len - i < ST_CHUNK ? len - i : ST_CHUNK;
        if (!st.fl->read(off + i, chunk, padded(k))) {
            return false;
        }
        *crc = crc16(*crc, (const uint8_t *)chunk, k);
    }
    return true;
}

/* Walks the log: fn(tag, len, offset of the value) for each whole record; stops at the first free word or at a record
 * cut by a reset (st.dirty), and leaves st.end there. */
template <typename F> void store_walk(Store &st, F fn)
{
    uint32_t off = 4;
    uint32_t magic = 0;
    st.end = 4;
    if (!st.fl->read(0, &magic, 4) || magic != ST_MAGIC) {
        st.dirty = true; /* never written by the SDK (erased, or what a factory firmware left): the first store erases */
        return;
    }
    st.dirty = false;
    while (off + 4 <= ST_SIZE) {
        uint32_t w = 0;
        if (!st.fl->read(off, &w, 4)) {
            st.dirty = true;
            break;
        }
        if (w == 0xFFFFFFFFu) {
            break; /* free from here on */
        }
        const uint8_t *h = (const uint8_t *)&w;
        uint16_t crc = crc16(0xFFFFu, h, 2);
        /* a length above its tag's (a value no store of this port writes) is taken as cut, too: never copied whole */
        if (h[0] == 0 || h[0] > ST_TAGS || h[1] > tag_max(h[0]) || off + 4 + padded(h[1]) > ST_SIZE || !value_crc(st, off + 4, h[1], &crc) ||
            crc != (uint16_t)(h[2] | h[3] << 8)) {
            st.dirty = true; /* cut by a reset: nothing after it is trusted, and the next store compacts */
            break;
        }
        fn(h[0], h[1], off + 4);
        off += 4 + padded(h[1]);
    }
    st.end = off;
}

/* How far the log may go: ST_LOG_END, or the whole sector for one of before that is past it already (no compaction, the
 * one risk, only to make room for the preferences) */
inline uint32_t log_limit(const Store &st)
{
    return st.end > ST_LOG_END ? ST_SIZE : ST_LOG_END;
}

inline void store_open(Store &st, const StoreFlash *fl)
{
    st.fl = fl;
    store_walk(st, [](uint8_t, uint8_t, uint32_t) {});
    st.open = true;
}

/* Where the last value of tag is: its length (and *at), or -1 when none. */
inline int store_find(Store &st, uint8_t tag, uint32_t *at)
{
    int len = -1;
    store_walk(st, [&](uint8_t t, uint8_t l, uint32_t off) {
        if (t == tag) {
            len = l;
            *at = off;
        }
    });
    return len;
}

/* The last value of tag into buf: its length, -1 when none (an empty one too), -2 when it does not fit cap or the flash did not read. */
inline int store_get(Store &st, uint8_t tag, uint8_t *buf, size_t cap)
{
    uint32_t at = 0, chunk[ST_CHUNK / 4];
    int len = st.open ? store_find(st, tag, &at) : -1;
    if (len <= 0) {
        return -1;
    }
    if ((size_t)len > cap) {
        return -2;
    }
    for (uint32_t i = 0; i < (uint32_t)len; i += ST_CHUNK) {
        uint32_t k = (uint32_t)len - i < ST_CHUNK ? (uint32_t)len - i : ST_CHUNK;
        if (!st.fl->read(at + i, chunk, padded(k))) {
            return -2;
        }
        memcpy(buf + i, chunk, k);
    }
    return len;
}

/* Whether tag's last value is val (an empty one is the same as none). */
inline bool store_same(Store &st, uint8_t tag, const uint8_t *val, uint8_t len)
{
    uint32_t at = 0, chunk[ST_CHUNK / 4];
    int kept = store_find(st, tag, &at);
    if (kept != len) {
        return len == 0 && kept < 0;
    }
    for (uint32_t i = 0; i < len; i += ST_CHUNK) {
        uint32_t k = len - i < ST_CHUNK ? len - i : ST_CHUNK;
        if (!st.fl->read(at + i, chunk, padded(k)) || memcmp(chunk, val + i, k) != 0) {
            return false;
        }
    }
    return true;
}

/* A record whose value is already at out + 4: its header and padding; its size. */
inline uint32_t seal(uint8_t *out, uint8_t tag, uint8_t len)
{
    out[0] = tag;
    out[1] = len;
    uint16_t crc = crc16(crc16(0xFFFFu, out, 2), out + 4, len);
    out[2] = (uint8_t)(crc & 0xFFu);
    out[3] = (uint8_t)(crc >> 8);
    memset(out + 4 + len, 0xFF, padded(len) - len);
    return 4 + padded(len);
}

/* The sector erased and written again with the last value of each tag, but the ones skip names (a factory reset), and
 * with tag's new value in place of its old one (tag 0: none). The new log is built in the RAM first (ST_IMAGE B, on the
 * stack for this call only); the magic goes last, so a sector cut in the middle reads as never written. */
inline bool store_compact(Store &st, uint8_t tag, const uint8_t *val, uint8_t len, bool (*skip)(uint8_t))
{
    uint32_t image[(ST_IMAGE + 3u) / 4u];
    uint8_t *img = (uint8_t *)image;
    uint32_t used = 4;
    if (tag != 0 && len > tag_max(tag)) {
        return false;
    }
    for (uint8_t t = 1; t <= ST_TAGS; t++) {
        if (skip != nullptr && skip(t)) {
            continue;
        }
        if (t == tag) {
            if (len > 0) {
                memcpy(img + used + 4, val, len);
                used += seal(img + used, t, len);
            }
            continue;
        }
        /* the last whole value (a walk stops at a cut record: what is before it is whole), read in place */
        uint32_t at = 0;
        int l = store_find(st, t, &at);
        if (l > 0) {
            if (!st.fl->read(at, img + used + 4, padded((uint32_t)l))) {
                return false;
            }
            used += seal(img + used, t, (uint8_t)l);
        }
    }
    if (!st.fl->erase()) {
        return false;
    }
    if (used > 4 && !st.fl->write(4, image + 1, used - 4)) {
        return false;
    }
    image[0] = ST_MAGIC;
    if (!st.fl->write(0, image, 4)) {
        return false;
    }
    st.end = used;
    st.dirty = false;
    return true;
}

/* What the factory reset keeps (devui_reset_keeps_key): the clock floor, the owner keys an OWNER_KEY brought, the
 * firmware update's state (the floor of security_version must never go back) and the reset the cloud has not confirmed;
 * and the port's own: the product's mark and, but for a new_key (DEVUI_RESET_NEW_KEY), the identity key */
inline bool reset_keeps(uint8_t tag, bool new_key)
{
    return tag == TAG_FLOOR || tag == TAG_OKEYS || (tag >= TAG_FW_FLOOR && tag <= TAG_RESET) ||
           (tag == TAG_KEY && !new_key);
}

inline bool reset_skips(uint8_t tag)
{
    return !reset_keeps(tag, false);
}

inline bool reset_skips_key(uint8_t tag)
{
    return !reset_keeps(tag, true);
}

/* --- the preferences --- */

/* Whether the sector's end is theirs: not while a log a firmware of before wrote still goes through it. */
inline bool prefs_room(const Store &st)
{
    return st.open && st.end <= ST_LOG_END;
}

/* Walks them: fn(length, offset of the value, whole) for each record; where the next one goes, or ST_SIZE when a power
 * cut left a head that says nothing (no more room until a compaction). */
template <typename F> uint32_t prefs_walk(const Store &st, F fn)
{
    uint32_t off = ST_PREFS;
    while (off + 4u <= ST_SIZE) {
        uint32_t w = 0;
        if (!st.fl->read(off, &w, 4)) {
            return ST_SIZE;
        }
        if (w == 0xFFFFFFFFu) {
            return off;
        }
        const uint8_t *h = (const uint8_t *)&w;
        if (h[1] > DEVUI_PREFS_STORE_MAX || off + 4u + padded(h[1]) > ST_SIZE) {
            return ST_SIZE;
        }
        uint16_t crc = crc16(0xFFFFu, h, 2);
        fn(h[1], off + 4u,
           h[0] == PREFS_MARK && value_crc(st, off + 4u, h[1], &crc) && crc == (uint16_t)(h[2] | h[3] << 8));
        off += 4u + padded(h[1]);
    }
    return ST_SIZE;
}

/* The last whole ones into buf: their length, -1 when none, -2 when they do not fit cap or the flash did not read. */
inline int prefs_get(const Store &st, uint8_t *buf, size_t cap)
{
    uint32_t at = 0, chunk[ST_CHUNK / 4];
    int len = -1;
    if (!prefs_room(st)) {
        return -1;
    }
    (void)prefs_walk(st, [&](uint8_t l, uint32_t off, bool whole) {
        if (whole) {
            len = l;
            at = off;
        }
    });
    if (len > 0 && (size_t)len > cap) {
        return -2;
    }
    for (uint32_t i = 0; len > 0 && i < (uint32_t)len; i += ST_CHUNK) {
        uint32_t k = (uint32_t)len - i < ST_CHUNK ? (uint32_t)len - i : ST_CHUNK;
        if (!st.fl->read(at + i, chunk, padded(k))) {
            return -2;
        }
        memcpy(buf + i, chunk, k);
    }
    return len;
}

/* Every record turned to zeros where it is (no erase: a NOR flash turns 1 into 0), the oldest first: cut by a reset, the
 * last one stays the last. The former owner's zone and language leave the chip. */
inline bool prefs_wipe(const Store &st)
{
    const uint32_t zero[ST_CHUNK / 4] = {0};
    bool ok = true;
    if (!prefs_room(st)) {
        return true;
    }
    (void)prefs_walk(st, [&](uint8_t l, uint32_t off, bool) {
        uint32_t head = (uint32_t)l << 8, was = 0; /* the length stays: the walk goes on over it */
        ok = st.fl->read(off - 4u, &was, 4) && ok;
        if (was == head) {
            return; /* wiped already */
        }
        for (uint32_t i = 0; i < padded(l); i += ST_CHUNK) {
            ok = st.fl->write(off + i, zero, padded(l) - i < ST_CHUNK ? padded(l) - i : ST_CHUNK) && ok;
        }
        ok = st.fl->write(off - 4u, &head, 4) && ok;
    });
    return ok;
}

/* The preferences as the core stores them (DEVUI_STORE_PREFS_KEY; one byte 0: none). False when they are not kept. With
 * no room, the old ones go too: a zone of before is worse than none, and the next connection says it. */
inline bool prefs_set(Store &st, const uint8_t *val, uint8_t len);

/* The factory reset's erase. With the key staying, no compaction (above, the one risk): an empty value is appended for
 * each value that goes, 4 B each, so a power cut never finds the sector without the key; only a log with no room, or
 * with a record cut, is compacted. What went stays in the sector's bytes until the next compaction, as any old value
 * does; with a new identity the compaction erases the old key for real. */
inline bool store_reset(Store &st, bool new_key)
{
    if (!new_key) {
        bool has[ST_TAGS + 1u] = {false};
        uint32_t need = 0;
        store_walk(st, [&](uint8_t t, uint8_t l, uint32_t) { has[t] = l > 0 && reset_skips(t); });
        for (uint8_t t = 1; t <= ST_TAGS; t++) {
            need += has[t] ? 4u : 0u;
        }
        bool ok = !st.dirty && st.end + need <= log_limit(st);
        ok = ok && prefs_wipe(st);
        for (uint8_t t = 1; t <= ST_TAGS && ok; t++) {
            uint32_t rec = 0;
            if (has[t]) {
                seal((uint8_t *)&rec, t, 0);
                ok = st.fl->write(st.end, &rec, 4);
                st.end += ok ? 4u : 0u;
            }
        }
        if (ok) {
            return true;
        }
    }
    return store_compact(st, 0, nullptr, 0, new_key ? reset_skips_key : reset_skips);
}

/* Whether the last HELLO_ACK said the board has an owner (TAG_OWNER) */
inline bool store_owned(Store &st)
{
    uint8_t v = 0;
    return store_get(st, TAG_OWNER, &v, 1) == 1 && v == OWNER_OWNED;
}

/* tag's value, as it is: appended, or the sector compacted when the log is full (or, in the limbo, past half: above) */
inline bool store_set(Store &st, uint8_t tag, const uint8_t *val, uint8_t len)
{
    if (!st.open || len > tag_max(tag)) {
        return false;
    }
    if (store_same(st, tag, val, len)) {
        return true; /* the same value: the flash is not written again (store_find walked the log: st is fresh) */
    }
    uint32_t need = 4 + padded(len);
    /* in the limbo, past half the sector: compacted now, while losing it costs no owner; never on the store that gives
     * the board its owner (that one appends, and the board has an owner with about half of the sector free), nor on the
     * factory reset's (store_reset) */
    bool early = st.end > ST_SIZE / 2 && tag != TAG_RESET && !(tag == TAG_OWNER && len == 1 && val[0] == OWNER_OWNED) && !store_owned(st);
    if (!st.dirty && !early && st.end + need <= log_limit(st)) {
        uint32_t rec[(4u + ST_VALUE_MAX) / 4u];
        if (len > 0) {
            memcpy((uint8_t *)rec + 4, val, len);
        }
        seal((uint8_t *)rec, tag, len);
        if (st.fl->write(st.end, rec, need)) {
            st.end += need;
            return true;
        }
    }
    return store_compact(st, tag, val, len, nullptr);
}

inline bool prefs_set(Store &st, const uint8_t *val, uint8_t len)
{
    const bool none = len == 0u || (len == 1u && val[0] == 0u);
    if (!st.open || len > DEVUI_PREFS_STORE_MAX) {
        return false;
    }
    const bool owned = store_owned(st); /* and st.end is of now */
    if (!prefs_room(st) || (st.dirty && !none)) {
        return none; /* a log with a record cut: its next store compacts, and would erase them */
    }
    uint32_t next = prefs_walk(st, [](uint8_t, uint32_t, bool) {});
    if (none) {
        /* in the limbo, where losing the sector costs no owner: room again for the next one's */
        return !owned && next > ST_PREFS + 256u ? store_compact(st, 0, nullptr, 0, nullptr) : prefs_wipe(st);
    }
    uint32_t rec[(4u + ((DEVUI_PREFS_STORE_MAX + 3u) & ~3u)) / 4u];
    int kept = prefs_get(st, (uint8_t *)rec, sizeof rec);
    if (kept == len && memcmp(rec, val, len) == 0) {
        return true; /* the same: the flash is not written again */
    }
    if (next + 4u + padded(len) > ST_SIZE) {
        (void)prefs_wipe(st);
        return false;
    }
    memcpy((uint8_t *)rec + 4, val, len);
    return st.fl->write(next, rec, seal((uint8_t *)rec, PREFS_MARK, len));
}

/* Whether a RECONNECT_WINDOW_MS of now ms may leave the stored one as it is (above): within [stored / 2,
 * stored * 5 / 4]. */
inline bool window_keeps(uint32_t stored, uint32_t now)
{
    return now >= stored / 2u && (uint64_t)now * 4u <= (uint64_t)stored * 5u;
}

/* A value of the core (the HAL's store): as store_set, but the window only when it moved out of window_keeps'. */
inline bool store_put(Store &st, uint8_t tag, const uint8_t *val, uint8_t len)
{
    if (tag == TAG_WINDOW && len == 4u) {
        uint8_t b[4];
        if (store_get(st, TAG_WINDOW, b, sizeof b) == 4) {
            uint32_t stored = (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
            uint32_t now = (uint32_t)val[0] | (uint32_t)val[1] << 8 | (uint32_t)val[2] << 16 | (uint32_t)val[3] << 24;
            if (window_keeps(stored, now)) {
                return true;
            }
        }
    }
    return store_set(st, tag, val, len);
}

/* What devui_start does with the mark of the firmware's product (TAG_PKEY), as the ESP32's product_check:
 *   - none kept (a board new, or of an SDK of before, or after a factory reset): this firmware's is stored, nothing
 *     else, so no board resets by updating the SDK;
 *   - the same: nothing;
 *   - another, and keep (devui_config_t.keep_on_product_change): the new one is stored, the identity, owner and
 *     product stay;
 *   - another: nothing is written here; the port does the factory reset once the connection opens, and stores the new
 *     mark only after the erase (a power cut before it leaves the old one, and the next boot tries again).
 * MARK_FAILED: the flash did not take the new mark (or did not read the old one). */
enum ProductMark : uint8_t { MARK_STORED, MARK_SAME, MARK_KEPT, MARK_RESET, MARK_FAILED };

inline ProductMark product_check(Store &st, const uint8_t mark[PRODUCT_MARK_LEN], bool keep)
{
    uint8_t kept[PRODUCT_MARK_LEN];
    int n = store_get(st, TAG_PKEY, kept, sizeof kept);
    if (n == -2) {
        return MARK_FAILED;
    }
    if (n != (int)PRODUCT_MARK_LEN) {
        return store_set(st, TAG_PKEY, mark, PRODUCT_MARK_LEN) ? MARK_STORED : MARK_FAILED;
    }
    if (memcmp(kept, mark, PRODUCT_MARK_LEN) == 0) {
        return MARK_SAME;
    }
    if (keep) {
        return store_set(st, TAG_PKEY, mark, PRODUCT_MARK_LEN) ? MARK_KEPT : MARK_FAILED;
    }
    return MARK_RESET;
}

} // namespace devui8266

#endif /* DEVUI_8266_STORE_H */
