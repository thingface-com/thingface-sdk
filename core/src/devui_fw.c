#include "devui/devui_fw.h"

#include <string.h>

/* --- the HELLO's TLVs (§13m.1) ------------------------------------------------------------------------------------ */

static bool put_u32(uint8_t *p, size_t cap, size_t *used, uint8_t type, uint32_t v)
{
    uint8_t b[4];
    devui_put_u32(b, v);
    return devui_tlv_put(p, cap, used, type, b, 4);
}

bool devui_fw_hello_put(const devui_fw_hello_t *h, uint8_t *p, size_t cap, size_t *used)
{
    size_t at = *used, plen;
    bool ok;
    if (h->caps == 0u) {
        return true; /* no OTA: no TLV (the cloud then offers nothing) */
    }
    ok = put_u32(p, cap, &at, DEVUI_TLV_FW_CAPS, h->caps);
    if (ok && h->partition != NULL && h->partition[0] != '\0') {
        plen = strlen(h->partition);
        ok = plen <= DEVUI_FW_PARTITION_MAX &&
             devui_tlv_put(p, cap, &at, DEVUI_TLV_FW_PARTITION, h->partition, (uint16_t)plen);
    }
    ok = ok && put_u32(p, cap, &at, DEVUI_TLV_FW_SPACE, h->space);
    if (ok && h->n_keys > 0u && h->key_ids != NULL) {
        uint8_t ids[DEVUI_FW_KEY_ID_LEN * DEVUI_FW_KEYS_MAX];
        uint8_t n = h->n_keys > DEVUI_FW_KEYS_MAX ? (uint8_t)DEVUI_FW_KEYS_MAX : h->n_keys, i;
        for (i = 0; i < n; i++) {
            memcpy(ids + (size_t)i * DEVUI_FW_KEY_ID_LEN, h->key_ids[i], DEVUI_FW_KEY_ID_LEN);
        }
        ok = devui_tlv_put(p, cap, &at, DEVUI_TLV_FW_KEY_ID, ids, (uint16_t)(n * DEVUI_FW_KEY_ID_LEN));
    }
    if (ok && h->has_release && h->release != 0u) { /* never 0 on the wire (§13m.1) */
        ok = put_u32(p, cap, &at, DEVUI_TLV_FW_RELEASE, h->release);
    }
    ok = ok && put_u32(p, cap, &at, DEVUI_TLV_FW_SECURITY_VERSION, h->security_version);
    if (ok && h->has_last) {
        ok = devui_tlv_put(p, cap, &at, DEVUI_TLV_FW_LAST, h->last, 6);
    }
    if (ok) {
        *used = at;
    }
    return ok;
}

/* --- FW_OFFER, FW_STATUS, FW_WANT (§13m.2 to §13m.4) -------------------------------------------------------------- */

bool devui_fw_offer_read(const uint8_t *payload, size_t len, devui_fw_offer_t *out)
{
    devui_tlv_iter_t it;
    devui_tlv_t t;
    unsigned seen = 0;
    memset(out, 0, sizeof *out);
    devui_tlv_iter_init(&it, payload, len);
    while (devui_tlv_next(&it, &t) == DEVUI_TLV_OK) {
        if (!devui_tlv_allowed(DEVUI_T_FW_OFFER, t.type) || !devui_tlv_size_ok(DEVUI_T_FW_OFFER, t.type, t.len)) {
            continue;
        }
        switch (t.type) {
        case DEVUI_TLV_FW_RELEASE:
            out->release = devui_get_u32(t.value);
            seen |= 1u;
            break;
        case DEVUI_TLV_FW_MODE:
            out->mode = t.value[0];
            seen |= 2u;
            break;
        case DEVUI_TLV_FW_SIZE:
            out->size = devui_get_u32(t.value);
            seen |= 4u;
            break;
        case DEVUI_TLV_FW_SHA256:
            memcpy(out->sha256, t.value, 32);
            seen |= 8u;
            break;
        case DEVUI_TLV_FW_SECURITY_VERSION:
            out->security_version = devui_get_u32(t.value);
            seen |= 16u;
            break;
        case DEVUI_TLV_FW_KEY_ID:
            memcpy(out->key_id, t.value, DEVUI_FW_KEY_ID_LEN);
            seen |= 32u;
            break;
        case DEVUI_TLV_FW_VERSION:
            out->version_len = (uint8_t)t.len;
            memcpy(out->version, t.value, t.len);
            out->version[t.len] = '\0';
            seen |= 64u;
            break;
        case DEVUI_TLV_FW_URL:
            out->url = t.value;
            out->url_len = t.len;
            break;
        case DEVUI_TLV_FW_ATTACH:
            /* the receiver checked its form (§13m.2, rule 5): one that does not read is left out */
            if (devui_fw_attach_read(t.value, t.len, NULL, &out->n_attach)) {
                out->attach = t.value;
                out->attach_len = t.len;
            } else {
                out->n_attach = 0;
            }
            break;
        default:
            break;
        }
    }
    return seen == 127u;
}

size_t devui_fw_status_payload(const devui_fw_status_t *s, uint8_t *out, size_t cap)
{
    size_t used = 0;
    bool ok = put_u32(out, cap, &used, DEVUI_TLV_FW_RELEASE, s->release) &&
              devui_tlv_put(out, cap, &used, DEVUI_TLV_FW_STATE, &s->state, 1);
    if (ok && s->state == DEVUI_FW_REFUSED) {
        ok = devui_tlv_put(out, cap, &used, DEVUI_TLV_FW_REASON, &s->reason, 1);
    } else if (ok && s->state == DEVUI_FW_DOWNLOADING) {
        uint8_t pct = s->progress > 100u ? 100u : s->progress;
        ok = devui_tlv_put(out, cap, &used, DEVUI_TLV_FW_PROGRESS, &pct, 1);
    } else if (ok && (s->state == DEVUI_FW_FAILED || (s->state == DEVUI_FW_REVERTED && s->error != 0u))) {
        ok = devui_tlv_put(out, cap, &used, DEVUI_TLV_FW_ERROR, &s->error, 1);
    }
    if (ok && s->has_detail) {
        ok = put_u32(out, cap, &used, DEVUI_TLV_FW_DETAIL, s->detail);
    }
    if (ok && s->state == DEVUI_FW_REFUSED && s->reason == DEVUI_FW_R_DEFERRED && s->retry_after_ms != 0u) {
        ok = put_u32(out, cap, &used, DEVUI_TLV_RETRY_AFTER_MS, s->retry_after_ms);
    }
    if (ok && s->text != NULL) {
        size_t n = strlen(s->text);
        ok = devui_tlv_put(out, cap, &used, DEVUI_TLV_TEXT, s->text, (uint16_t)(n > 128u ? 128u : n));
    }
    return ok ? used : 0u;
}

size_t devui_fw_want_payload(uint32_t release, uint32_t offset, uint32_t credit, uint8_t *out, size_t cap)
{
    size_t used = 0;
    if (!(put_u32(out, cap, &used, DEVUI_TLV_FW_RELEASE, release) && put_u32(out, cap, &used, DEVUI_TLV_OFFSET, offset) &&
          put_u32(out, cap, &used, DEVUI_TLV_CREDIT_BYTES, credit))) {
        return 0;
    }
    return used;
}

/* --- the envelope (firmware-1.md §3, §4) -------------------------------------------------------------------------- */

static const uint8_t magic[4] = {'D', 'V', 'F', 'W'};

uint8_t devui_fw_header_read(const uint8_t raw[DEVUI_FW_HEADER_LEN], devui_fw_header_t *out)
{
    size_t i;
    memset(out, 0, sizeof *out);
    out->format = raw[4];
    out->version_len = raw[5];
    out->header_len = devui_get_u16(raw + 6);
    out->chip = devui_get_u16(raw + 8);
    out->flags = devui_get_u16(raw + 10);
    out->security_version = devui_get_u32(raw + 12);
    out->release = devui_get_u32(raw + 16);
    out->image_size = devui_get_u32(raw + 20);
    memcpy(out->image_sha256, raw + 24, 32);
    memcpy(out->key_id, raw + 56, 8);
    memcpy(out->signature, raw + 96, 64);
    if (memcmp(raw, magic, 4) != 0 || out->format != 1u || out->header_len != DEVUI_FW_HEADER_LEN ||
        out->flags != 0u || out->version_len == 0u || out->version_len > DEVUI_FW_VERSION_MAX ||
        out->release == 0u || out->image_size < DEVUI_FW_IMAGE_MIN) {
        return DEVUI_FW_E_HEADER;
    }
    for (i = 0; i < DEVUI_FW_VERSION_MAX; i++) {
        uint8_t b = raw[64 + i];
        if (i < out->version_len ? b == 0u : b != 0u) {
            return DEVUI_FW_E_HEADER; /* a 0 inside the version, or anything but 0 after it */
        }
    }
    memcpy(out->version, raw + 64, out->version_len);
    out->version[out->version_len] = '\0';
    return 0;
}

void devui_fw_header_fields(const devui_fw_header_t *h, uint8_t out[DEVUI_FW_SIGNED_LEN])
{
    size_t vl = h->version_len > DEVUI_FW_VERSION_MAX ? DEVUI_FW_VERSION_MAX : h->version_len;
    memset(out, 0, DEVUI_FW_SIGNED_LEN);
    memcpy(out, magic, 4);
    out[4] = h->format;
    out[5] = h->version_len;
    devui_put_u16(out + 6, h->header_len);
    devui_put_u16(out + 8, h->chip);
    devui_put_u16(out + 10, h->flags);
    devui_put_u32(out + 12, h->security_version);
    devui_put_u32(out + 16, h->release);
    devui_put_u32(out + 20, h->image_size);
    memcpy(out + 24, h->image_sha256, 32);
    memcpy(out + 56, h->key_id, 8);
    memcpy(out + 64, h->version, vl);
}

void devui_fw_signed_message(const uint8_t raw[DEVUI_FW_HEADER_LEN], uint8_t out[DEVUI_FW_SIGNED_MSG_LEN])
{
    static const char ctx[] = "devui.1/firmware"; /* and its 0: 17 B (§4) */
    memcpy(out, ctx, sizeof ctx);
    memcpy(out + sizeof ctx, raw, DEVUI_FW_SIGNED_LEN);
}

int devui_fw_key_id(const devui_crypto_t *crypto, const uint8_t pub[32], uint8_t out[8])
{
    uint8_t h[32];
    if (crypto->sha256 == NULL || crypto->sha256(crypto->ctx, pub, 32, h) != DEVUI_OK) {
        return DEVUI_ERR;
    }
    memcpy(out, h, 8);
    return DEVUI_OK;
}

/* y >= p = 2^255 - 19, the sign bit aside: the encoding is not canonical (§4) */
static bool not_canonical(const uint8_t e[32])
{
    size_t i;
    if ((e[31] & 0x7Fu) != 0x7Fu || e[0] < 0xEDu) {
        return false;
    }
    for (i = 1; i < 31; i++) {
        if (e[i] != 0xFFu) {
            return false;
        }
    }
    return true;
}

/* libsodium's ge25519_has_small_order: the encodings of the points of order 1, 2, 4 and 8 (and the non-canonical ones
 * of p and p + 1), compared with the sign bit aside */
static bool small_order(const uint8_t e[32])
{
    static const uint8_t list[7][32] = {
        {0x00}, /* 0, order 4 */
        {0x01}, /* 1, order 1 */
        {0x26, 0xe8, 0x95, 0x8f, 0xc2, 0xb2, 0x27, 0xb0, 0x45, 0xc3, 0xf4, 0x89, 0xf2, 0xef, 0x98, 0xf0,
         0xd5, 0xdf, 0xac, 0x05, 0xd3, 0xc6, 0x33, 0x39, 0xb1, 0x38, 0x02, 0x88, 0x6d, 0x53, 0xfc, 0x05}, /* order 8 */
        {0xc7, 0x17, 0x6a, 0x70, 0x3d, 0x4d, 0xd8, 0x4f, 0xba, 0x3c, 0x0b, 0x76, 0x0d, 0x10, 0x67, 0x0f,
         0x2a, 0x20, 0x53, 0xfa, 0x2c, 0x39, 0xcc, 0xc6, 0x4e, 0xc7, 0xfd, 0x77, 0x92, 0xac, 0x03, 0x7a}, /* order 8 */
        {0xec, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
         0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f}, /* p - 1 */
        {0xed, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
         0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f}, /* p */
        {0xee, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
         0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f}, /* p + 1 */
    };
    size_t j, i;
    for (j = 0; j < 7; j++) {
        uint8_t d = 0;
        for (i = 0; i < 31; i++) {
            d = (uint8_t)(d | (e[i] ^ list[j][i]));
        }
        d = (uint8_t)(d | ((e[31] & 0x7Fu) ^ list[j][31]));
        if (d == 0u) {
            return true;
        }
    }
    return false;
}

/* S < L = 2^252 + 27742317777372353535851937790883648493, both little-endian */
static bool below_l(const uint8_t s[32])
{
    static const uint8_t l[32] = {0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7,
                                  0xa2, 0xde, 0xf9, 0xde, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10};
    size_t i = 32;
    while (i-- > 0) {
        if (s[i] != l[i]) {
            return s[i] < l[i];
        }
    }
    return false; /* S == L */
}

bool devui_fw_ed25519_verify(const devui_crypto_t *crypto, const uint8_t pub[32], const uint8_t *msg, size_t len,
                             const uint8_t sig[64])
{
    if (crypto->ed25519_verify == NULL || not_canonical(pub) || small_order(pub) || not_canonical(sig) ||
        !below_l(sig + 32)) {
        return false;
    }
    return crypto->ed25519_verify(crypto->ctx, pub, msg, len, sig) == DEVUI_OK;
}

/* --- the checks before the first byte written (firmware-1.md §5) -------------------------------------------------- */

uint8_t devui_fw_check(const devui_crypto_t *crypto, const devui_fw_board_t *b, const uint8_t raw[DEVUI_FW_HEADER_LEN],
                       const uint8_t peek[DEVUI_FW_PEEK], devui_fw_header_t *out, uint8_t *key)
{
    uint8_t msg[DEVUI_FW_SIGNED_MSG_LEN], id[8];
    const devui_fw_offer_t *o = b->offer;
    uint8_t i, found = 0xFFu;
    /* 1. the form */
    if (devui_fw_header_read(raw, out) != 0u) {
        return DEVUI_FW_E_HEADER;
    }
    /* 2. a key of the ring: the fingerprint only selects it */
    for (i = 0; i < b->n_keys && i < DEVUI_FW_KEYS_MAX && found == 0xFFu; i++) {
        if (devui_fw_key_id(crypto, b->keys[i], id) == DEVUI_OK && memcmp(id, out->key_id, 8) == 0) {
            found = i;
        }
    }
    if (found == 0xFFu) {
        return DEVUI_FW_E_KEY;
    }
    /* 3. the Ed25519 with that key: from here on every field checked is authentic */
    devui_fw_signed_message(raw, msg);
    if (!devui_fw_ed25519_verify(crypto, b->keys[found], msg, sizeof msg, out->signature)) {
        return DEVUI_FW_E_SIGNATURE;
    }
    /* 4. the chip */
    if (out->chip != b->chip) {
        return DEVUI_FW_E_CHIP;
    }
    /* 5. the floor */
    if (out->security_version < b->floor) {
        return DEVUI_FW_E_DOWNGRADE;
    }
    /* 6. the offer the board accepted */
    if (o == NULL || out->release != o->release || out->image_size != o->size ||
        memcmp(out->image_sha256, o->sha256, 32) != 0 || out->security_version != o->security_version ||
        memcmp(out->key_id, o->key_id, 8) != 0 || out->version_len != o->version_len ||
        memcmp(out->version, o->version, out->version_len) != 0) {
        return DEVUI_FW_E_OFFER;
    }
    /* 7. the space */
    if (out->image_size > b->space) {
        return DEVUI_FW_E_SIZE;
    }
    /* 8. an image of the chip: 0xE9 and, out of the ESP8266, the chip_id of the esp_image_header_t (offset 12) */
    if (peek[0] != DEVUI_FW_IMAGE_MAGIC || (b->chip != DEVUI_FW_CHIP_ESP8266 && devui_get_u16(peek + 12) != b->chip)) {
        return DEVUI_FW_E_IMAGE;
    }
    /* 9. the chip's revision (1.4.0, the variants of a release): the image's range, min_chip_rev_full at 15 and
     * max_chip_rev_full at 17 of the esp_image_header_t, a maximum of 0 or 0xFFFF being open as the IDF's bootloader
     * reads it. The IDF refuses such an image only in the esp_ota_end, after the whole download */
    if (b->chip != DEVUI_FW_CHIP_ESP8266 && b->rev_known) {
        uint16_t min = devui_get_u16(peek + 15), max = devui_get_u16(peek + 17);
        if (b->rev < min || (max != 0u && max != 0xFFFFu && b->rev > max)) {
            return DEVUI_FW_E_CHIP;
        }
    }
    *key = found;
    return 0;
}

/* --- the stream (firmware-1.md §5, §6) ---------------------------------------------------------------------------- */

void devui_fw_pipe_init(devui_fw_pipe_t *p, const devui_crypto_t *crypto, const devui_fw_board_t *board,
                        const devui_fw_sink_t *sink)
{
    memset(p, 0, sizeof *p);
    p->crypto = crypto;
    p->board = *board;
    p->sink = *sink;
}

static uint8_t pipe_fail(devui_fw_pipe_t *p, uint8_t error, bool refused)
{
    p->error = error;
    p->refused = refused;
    return error;
}

/* image bytes to the stream's hash and to the slot */
static uint8_t pipe_image(devui_fw_pipe_t *p, const uint8_t *data, size_t n)
{
    int32_t rc;
    if (n == 0u) {
        return 0;
    }
    if (n > (size_t)(p->hdr.image_size - p->written)) {
        return pipe_fail(p, DEVUI_FW_E_SIZE, false); /* a byte past the image_size: at once (§6) */
    }
    p->sink.hash_update(p->sink.ctx, data, n);
    rc = p->sink.write(p->sink.ctx, data, n);
    if (rc != 0) {
        p->detail = rc;
        return pipe_fail(p, DEVUI_FW_E_FLASH, false);
    }
    p->written += (uint32_t)n;
    return 0;
}

uint8_t devui_fw_pipe_feed(devui_fw_pipe_t *p, const uint8_t *data, size_t n)
{
    if (p->error != 0u) {
        return p->error;
    }
    p->received += n;
    if (!p->writing) {
        size_t take = sizeof p->head - p->have;
        uint8_t e;
        int32_t rc;
        if (take > n) {
            take = n;
        }
        memcpy(p->head + p->have, data, take);
        p->have += take;
        data += take;
        n -= take;
        if (p->have < sizeof p->head) {
            devui_fw_header_t form;
            if (p->have >= DEVUI_FW_HEADER_LEN && devui_fw_header_read(p->head, &form) != 0u) {
                /* step 1 at once: a header out of form (an image_size under the 24 B of the esp_image_header_t among
                 * them) waits for no byte of the image, which may never come */
                return pipe_fail(p, DEVUI_FW_E_HEADER, true);
            }
            return 0; /* step 0: the header and the image's first 24 B before anything */
        }
        e = devui_fw_check(p->crypto, &p->board, p->head, p->head + DEVUI_FW_HEADER_LEN, &p->hdr, &p->key);
        if (e != 0u) {
            if (e == DEVUI_FW_E_CHIP && p->board.rev_known && p->hdr.chip == p->board.chip) {
                /* step 9 (the chip is the board's, the revision is out of the image's range): the board's revision,
                 * for the FW_DETAIL; step 4 (another chip) goes with none */
                p->detail = (int32_t)p->board.rev;
            }
            return pipe_fail(p, e, true); /* nothing written */
        }
        rc = p->sink.begin(p->sink.ctx, p->hdr.image_size);
        if (rc != 0) {
            p->detail = rc;
            return pipe_fail(p, DEVUI_FW_E_FLASH, true);
        }
        p->sink.hash_begin(p->sink.ctx);
        p->hashing = true;
        p->writing = true;
        e = pipe_image(p, p->head + DEVUI_FW_HEADER_LEN, DEVUI_FW_PEEK);
        if (e != 0u) {
            return e;
        }
    }
    return pipe_image(p, data, n);
}

uint8_t devui_fw_pipe_finish(devui_fw_pipe_t *p)
{
    uint8_t h[32];
    if (p->error != 0u) {
        return p->error;
    }
    if (!p->writing) {
        return pipe_fail(p, DEVUI_FW_E_SIZE, true); /* step 0: it ended before the header and the 24 B */
    }
    if (p->written != p->hdr.image_size) {
        return pipe_fail(p, DEVUI_FW_E_SIZE, false); /* the artifact ended before the image_size */
    }
    p->sink.hash_end(p->sink.ctx, h);
    p->hashing = false;
    if (memcmp(h, p->hdr.image_sha256, 32) != 0) {
        return pipe_fail(p, DEVUI_FW_E_HASH, false);
    }
    return 0;
}

void devui_fw_pipe_abort(devui_fw_pipe_t *p)
{
    uint8_t h[32];
    if (p->hashing) {
        p->sink.hash_end(p->sink.ctx, h); /* closed, and dropped */
        p->hashing = false;
    }
}

uint64_t devui_fw_pipe_total(const devui_fw_pipe_t *p)
{
    return p->writing ? (uint64_t)DEVUI_FW_HEADER_LEN + p->hdr.image_size : 0u;
}

/* --- the attachments (firmware-1.md §10, FW_ATTACH of §13m.2; SDK 1.7.0) ------------------------------------------ */

/* devui_fw_attach_name_ok and devui_fw_attach_read live in devui_rx.c (1.8.1): the receiver of the core checks the
 * FW_ATTACH of every FW_OFFER, also in an app with no OTA component, which does not build this file */

static const uint8_t ax_magic[4] = {'D', 'V', 'A', 'X'};

uint8_t devui_fw_ax_header_read(const uint8_t raw[DEVUI_FW_AX_HEADER_LEN], devui_fw_ax_header_t *out)
{
    size_t i;
    memset(out, 0, sizeof *out);
    out->format = raw[4];
    out->version_len = raw[5];
    out->header_len = devui_get_u16(raw + 6);
    out->name_len = raw[8];
    out->release = devui_get_u32(raw + 12);
    out->image_size = devui_get_u32(raw + 16);
    memcpy(out->image_sha256, raw + 20, 32);
    memcpy(out->key_id, raw + 52, 8);
    memcpy(out->signature, raw + 108, 64);
    if (memcmp(raw, ax_magic, 4) != 0 || out->format != 1u || out->header_len != DEVUI_FW_AX_HEADER_LEN ||
        raw[9] != 0u || raw[10] != 0u || raw[11] != 0u || out->name_len == 0u ||
        out->name_len > DEVUI_FW_ATTACH_NAME_MAX || !devui_fw_attach_name_ok(raw + 60, out->name_len) ||
        out->version_len == 0u || out->version_len > DEVUI_FW_VERSION_MAX || out->release == 0u ||
        out->image_size == 0u) {
        return DEVUI_FW_E_HEADER;
    }
    for (i = out->name_len; i < 16u; i++) {
        if (raw[60 + i] != 0u) {
            return DEVUI_FW_E_HEADER; /* anything but 0 after the name */
        }
    }
    for (i = 0; i < DEVUI_FW_VERSION_MAX; i++) {
        uint8_t b = raw[76 + i];
        if (i < out->version_len ? b == 0u : b != 0u) {
            return DEVUI_FW_E_HEADER; /* a 0 inside the version, or anything but 0 after it */
        }
    }
    memcpy(out->name, raw + 60, out->name_len);
    memcpy(out->version, raw + 76, out->version_len);
    return 0;
}

void devui_fw_ax_header_fields(const devui_fw_ax_header_t *h, uint8_t out[DEVUI_FW_AX_SIGNED_LEN])
{
    size_t nl = h->name_len > DEVUI_FW_ATTACH_NAME_MAX ? DEVUI_FW_ATTACH_NAME_MAX : h->name_len;
    size_t vl = h->version_len > DEVUI_FW_VERSION_MAX ? DEVUI_FW_VERSION_MAX : h->version_len;
    memset(out, 0, DEVUI_FW_AX_SIGNED_LEN);
    memcpy(out, ax_magic, 4);
    out[4] = h->format;
    out[5] = h->version_len;
    devui_put_u16(out + 6, h->header_len);
    out[8] = h->name_len;
    devui_put_u32(out + 12, h->release);
    devui_put_u32(out + 16, h->image_size);
    memcpy(out + 20, h->image_sha256, 32);
    memcpy(out + 52, h->key_id, 8);
    memcpy(out + 60, h->name, nl);
    memcpy(out + 76, h->version, vl);
}

void devui_fw_ax_signed_message(const uint8_t raw[DEVUI_FW_AX_HEADER_LEN], uint8_t out[DEVUI_FW_AX_SIGNED_MSG_LEN])
{
    static const char ctx[] = "devui.1/attachment"; /* and its 0: 19 B (§10.3) */
    memcpy(out, ctx, sizeof ctx);
    memcpy(out + sizeof ctx, raw, DEVUI_FW_AX_SIGNED_LEN);
}

uint8_t devui_fw_ax_check(const devui_crypto_t *crypto, const devui_fw_ax_board_t *b,
                          const uint8_t raw[DEVUI_FW_AX_HEADER_LEN], devui_fw_ax_header_t *out, uint8_t *key)
{
    uint8_t msg[DEVUI_FW_AX_SIGNED_MSG_LEN], id[8];
    const devui_fw_attach_t *e = b->entry;
    uint8_t i, found = 0xFFu;
    /* 1. the form */
    if (devui_fw_ax_header_read(raw, out) != 0u) {
        return DEVUI_FW_E_HEADER;
    }
    /* 2. a key of the ring */
    for (i = 0; i < b->n_keys && i < DEVUI_FW_KEYS_MAX && found == 0xFFu; i++) {
        if (devui_fw_key_id(crypto, b->keys[i], id) == DEVUI_OK && memcmp(id, out->key_id, 8) == 0) {
            found = i;
        }
    }
    if (found == 0xFFu) {
        return DEVUI_FW_E_KEY;
    }
    /* 3. the Ed25519, with the attachment's domain */
    devui_fw_ax_signed_message(raw, msg);
    if (!devui_fw_ed25519_verify(crypto, b->keys[found], msg, sizeof msg, out->signature)) {
        return DEVUI_FW_E_SIGNATURE;
    }
    /* 4. the offer: its release, and the entry of its FW_ATTACH */
    if (e == NULL || out->release != b->release || out->name_len != e->name_len ||
        memcmp(out->name, e->name, out->name_len) != 0 || out->version_len != e->version_len ||
        memcmp(out->version, e->version, out->version_len) != 0 || out->image_size != e->size ||
        memcmp(out->image_sha256, e->sha256, 32) != 0) {
        return DEVUI_FW_E_OFFER;
    }
    /* 5. the partition */
    if (out->image_size > b->capacity) {
        return DEVUI_FW_E_SIZE;
    }
    *key = found;
    return 0;
}

void devui_fw_ax_pipe_init(devui_fw_ax_pipe_t *p, const devui_crypto_t *crypto, const devui_fw_ax_board_t *board,
                           const devui_fw_sink_t *sink)
{
    memset(p, 0, sizeof *p);
    p->crypto = crypto;
    p->board = *board;
    p->sink = *sink;
}

static uint8_t ax_fail(devui_fw_ax_pipe_t *p, uint8_t error, bool refused)
{
    p->error = error;
    p->refused = refused;
    return error;
}

uint8_t devui_fw_ax_pipe_feed(devui_fw_ax_pipe_t *p, const uint8_t *data, size_t n)
{
    int32_t rc;
    if (p->error != 0u) {
        return p->error;
    }
    if (p->done_have) {
        return DEVUI_FW_AX_HAVE;
    }
    if (!p->writing) {
        size_t take = sizeof p->head - p->have;
        uint8_t e;
        if (take > n) {
            take = n;
        }
        memcpy(p->head + p->have, data, take);
        p->have += take;
        data += take;
        n -= take;
        if (p->have < sizeof p->head) {
            return 0;
        }
        e = devui_fw_ax_check(p->crypto, &p->board, p->head, &p->hdr, &p->key);
        if (e != 0u) {
            return ax_fail(p, e, true); /* nothing written */
        }
        if (p->board.have) {
            p->done_have = true; /* the binding is proved by the signature; the image is already here (§10.4) */
            return DEVUI_FW_AX_HAVE;
        }
        rc = p->sink.begin(p->sink.ctx, p->hdr.image_size);
        if (rc != 0) {
            p->detail = rc;
            return ax_fail(p, DEVUI_FW_E_FLASH, true);
        }
        p->sink.hash_begin(p->sink.ctx);
        p->hashing = true;
        p->writing = true;
    }
    if (n == 0u) {
        return 0;
    }
    if (n > (size_t)(p->hdr.image_size - p->written)) {
        return ax_fail(p, DEVUI_FW_E_SIZE, false); /* a byte past the image_size: at once */
    }
    p->sink.hash_update(p->sink.ctx, data, n);
    rc = p->sink.write(p->sink.ctx, data, n);
    if (rc != 0) {
        p->detail = rc;
        return ax_fail(p, DEVUI_FW_E_FLASH, false);
    }
    p->written += (uint32_t)n;
    return 0;
}

uint8_t devui_fw_ax_pipe_finish(devui_fw_ax_pipe_t *p)
{
    uint8_t h[32];
    if (p->error != 0u) {
        return p->error;
    }
    if (p->done_have) {
        return 0;
    }
    if (!p->writing) {
        return ax_fail(p, DEVUI_FW_E_SIZE, true); /* step 0: it ended before the 172 B */
    }
    if (p->written != p->hdr.image_size) {
        return ax_fail(p, DEVUI_FW_E_SIZE, false);
    }
    p->sink.hash_end(p->sink.ctx, h);
    p->hashing = false;
    if (memcmp(h, p->hdr.image_sha256, 32) != 0) {
        return ax_fail(p, DEVUI_FW_E_HASH, false);
    }
    return 0;
}

void devui_fw_ax_pipe_abort(devui_fw_ax_pipe_t *p)
{
    uint8_t h[32];
    if (p->hashing) {
        p->sink.hash_end(p->sink.ctx, h); /* closed, and dropped */
        p->hashing = false;
    }
}
