#include "devui/devui_ota_engine.h"

#include <string.h>

/* What the board keeps: devui_ota_engine.h, DEVUI_OTA_KEY_* (the ESP8266's port maps each to a tag of its sector). */
#define KEY_FLOOR DEVUI_OTA_KEY_FLOOR
#define KEY_RUN DEVUI_OTA_KEY_RUN
#define KEY_LAST DEVUI_OTA_KEY_LAST
#define KEY_BRAKE DEVUI_OTA_KEY_BRAKE
#define KEY_DOING DEVUI_OTA_KEY_DOING
#define KEY_PEND DEVUI_OTA_KEY_PEND
#define KEY_NORB DEVUI_OTA_KEY_NORB
#define KEY_FLRING DEVUI_OTA_KEY_FLRING
#define KEY_AXPEND DEVUI_OTA_KEY_AXPEND
#define KEY_AXRUN DEVUI_OTA_KEY_AXRUN
#define KEY_AXPREV DEVUI_OTA_KEY_AXPREV

#define BRAKE_FAILS 3u

/* --- small things ------------------------------------------------------------------------------------------------- */

static void lock(devui_ota_t *e)
{
    if (e->port.lock != NULL) {
        e->port.lock(e->port.ctx);
    }
}

static void unlock(devui_ota_t *e)
{
    if (e->port.unlock != NULL) {
        e->port.unlock(e->port.ctx);
    }
}

static uint64_t now_ms(const devui_ota_t *e)
{
    return e->hal.clock.now_ms != NULL ? e->hal.clock.now_ms(e->hal.clock.ctx) : 0u;
}

static void logm(const devui_ota_t *e, devui_log_level_t level, const char *msg)
{
    if (e->hal.log.write != NULL) {
        e->hal.log.write(e->hal.log.ctx, level, msg);
    }
}

static bool load(const devui_ota_t *e, const char *key, uint8_t *buf, size_t n)
{
    size_t len = n;
    return e->hal.storage.load != NULL && e->hal.storage.load(e->hal.storage.ctx, key, buf, &len) == DEVUI_OK &&
           len == n;
}

static void save(devui_ota_t *e, const char *key, const uint8_t *buf, size_t n)
{
    if (e->hal.storage.store == NULL || e->hal.storage.store(e->hal.storage.ctx, key, buf, n) != DEVUI_OK) {
        logm(e, DEVUI_LOG_ERROR, DEVUI_STR("ota: the storage did not keep the OTA's state"));
    }
}

static void save_floor(devui_ota_t *e)
{
    uint8_t b[4];
    devui_put_u32(b, e->floor);
    save(e, KEY_FLOOR, b, sizeof b);
}

/* the floor's ring (1.19.0): the floor with the ring of the image running, at aplicada */
static void save_floor_ring(devui_ota_t *e)
{
    uint8_t b[DEVUI_OTA_LEN_FLRING];
    memset(b, 0, sizeof b);
    devui_put_u32(b, e->floor);
    b[4] = e->cfg.n_keys;
    memcpy(b + 5, e->key_ids, (size_t)e->cfg.n_keys * 8u);
    save(e, KEY_FLRING, b, sizeof b);
}

/* At the boot (1.19.0): the floor came with a ring of which this firmware carries no key, so it is another product's
 * (a board flashed by cable with another product's firmware): its floor says nothing of this product's releases and
 * goes back to 0. A record of another floor (raised by a firmware before the 1.19.0, after the ring): the floor stays.
 *
 * No record at all (1.25.0): the floor was raised before the 1.19.0, and nothing on the board says by which product.
 * With no update waiting for its confirmation (awaiting false), this firmware came by cable, and the floor goes back
 * to 0 as well: the board may be in another product now, where a floor it cannot account for only keeps every release
 * away, in silence. Awaiting, the firmware came by an OTA of the floor's own product: the floor stays, and gets its
 * ring at aplicada. */
static void floor_of_another_ring(devui_ota_t *e, bool awaiting)
{
    uint8_t b[DEVUI_OTA_LEN_FLRING];
    uint8_t i, j;
    if (e->floor == 0u) {
        return;
    }
    if (!load(e, KEY_FLRING, b, sizeof b)) {
        if (!awaiting) {
            e->floor = 0;
            save_floor(e);
            logm(e, DEVUI_LOG_WARN, DEVUI_STR("ota: a floor with no record of its keys, and a firmware that came by "
                                              "cable: back to 0"));
        }
        return;
    }
    if (devui_get_u32(b) != e->floor || b[4] == 0u || b[4] > DEVUI_FW_KEYS_MAX) {
        return;
    }
    for (i = 0; i < b[4]; i++) {
        for (j = 0; j < e->cfg.n_keys; j++) {
            if (memcmp(b + 5 + (size_t)i * 8u, e->key_ids[j], 8) == 0) {
                return;
            }
        }
    }
    e->floor = 0;
    save_floor(e);
    logm(e, DEVUI_LOG_WARN, DEVUI_STR("ota: the floor came from another product's keys: back to 0"));
}

static void save_run(devui_ota_t *e)
{
    uint8_t b[36];
    devui_put_u32(b, e->run_release);
    memcpy(b + 4, e->run_id, 32);
    save(e, KEY_RUN, b, sizeof b);
}

static void save_last(devui_ota_t *e)
{
    uint8_t b[7];
    memset(b, 0, sizeof b);
    if (e->has_last) {
        memcpy(b, e->last, 6);
        b[6] = e->last_owed ? 1u : 0u;
    }
    save(e, KEY_LAST, b, sizeof b);
}

static void save_brake(devui_ota_t *e)
{
    uint8_t b[6];
    devui_put_u32(b, e->brake_release);
    b[4] = e->brake_fails;
    b[5] = e->brake_suspended ? 1u : 0u;
    save(e, KEY_BRAKE, b, sizeof b);
}

static void save_doing(devui_ota_t *e, uint32_t release)
{
    uint8_t b[4];
    devui_put_u32(b, release);
    save(e, KEY_DOING, b, sizeof b);
}

static void save_pend(devui_ota_t *e)
{
    uint8_t b[40];
    devui_put_u32(b, e->pend_release);
    devui_put_u32(b + 4, e->pend_secver);
    memcpy(b + 8, e->pend_id, 32);
    save(e, KEY_PEND, b, sizeof b);
}

/* the record of a release's attachments (1.7.0; the entry grew in the 1.8.0): u32 release || u8 n || 4 x (u8 name_len
 * || 12 B name || u8 version_len || 32 B version || u32 size || 32 B sha256 || u32 release) */
static void save_ax(devui_ota_t *e, const char *key, const devui_ota_axrec_t *r)
{
    uint8_t b[DEVUI_OTA_LEN_AX];
    uint8_t i;
    if (!e->ax_on) {
        return; /* a port with no attachments keeps no such key (the ESP8266's sector has no tag for it) */
    }
    memset(b, 0, sizeof b);
    devui_put_u32(b, r->release);
    b[4] = r->n;
    for (i = 0; i < r->n && i < DEVUI_FW_ATTACH_MAX; i++) {
        uint8_t *at = b + 5 + (size_t)i * DEVUI_OTA_LEN_AX_ENTRY;
        const devui_ota_ax_info_t *a = &r->a[i];
        size_t nl = strlen(a->name), vl = strlen(a->version);
        at[0] = (uint8_t)nl;
        memcpy(at + 1, a->name, nl);
        at += 1u + DEVUI_FW_ATTACH_NAME_MAX;
        at[0] = (uint8_t)vl;
        memcpy(at + 1, a->version, vl);
        at += 1u + DEVUI_FW_VERSION_MAX;
        devui_put_u32(at, a->size);
        memcpy(at + 4, a->sha256, 32);
        devui_put_u32(at + 36, a->release);
    }
    save(e, key, b, sizeof b);
}

/* the 1.7.x's record (u32 release || u8 n || 4 x (u8 name_len || 12 B name || 32 B sha256)): the name and the SHA-256
 * only, the version empty, the size 0 and the release the record's */
#define LEN_AX_17 (5u + DEVUI_FW_ATTACH_MAX * (1u + DEVUI_FW_ATTACH_NAME_MAX + 32u))

static void load_ax(devui_ota_t *e, const char *key, devui_ota_axrec_t *r)
{
    uint8_t b[DEVUI_OTA_LEN_AX];
    uint8_t i;
    memset(r, 0, sizeof *r);
    if (!e->ax_on) {
        return;
    }
    if (!load(e, key, b, sizeof b)) {
        if (load(e, key, b, LEN_AX_17) && b[4] <= DEVUI_FW_ATTACH_MAX) {
            /* a board that promoted (or confirmed) a release under the 1.7.x */
            r->release = devui_get_u32(b);
            r->n = b[4];
            for (i = 0; i < r->n; i++) {
                const uint8_t *at = b + 5 + (size_t)i * (1u + DEVUI_FW_ATTACH_NAME_MAX + 32u);
                size_t nl = at[0] > DEVUI_FW_ATTACH_NAME_MAX ? DEVUI_FW_ATTACH_NAME_MAX : at[0];
                memcpy(r->a[i].name, at + 1, nl);
                r->a[i].name[nl] = '\0';
                memcpy(r->a[i].sha256, at + 1 + DEVUI_FW_ATTACH_NAME_MAX, 32);
                r->a[i].release = r->release;
            }
        }
        return;
    }
    if (b[4] > DEVUI_FW_ATTACH_MAX) {
        return;
    }
    r->release = devui_get_u32(b);
    r->n = b[4];
    for (i = 0; i < r->n; i++) {
        const uint8_t *at = b + 5 + (size_t)i * DEVUI_OTA_LEN_AX_ENTRY;
        devui_ota_ax_info_t *a = &r->a[i];
        size_t nl = at[0] > DEVUI_FW_ATTACH_NAME_MAX ? DEVUI_FW_ATTACH_NAME_MAX : at[0], vl;
        memcpy(a->name, at + 1, nl);
        a->name[nl] = '\0';
        at += 1u + DEVUI_FW_ATTACH_NAME_MAX;
        vl = at[0] > DEVUI_FW_VERSION_MAX ? DEVUI_FW_VERSION_MAX : at[0];
        memcpy(a->version, at + 1, vl);
        a->version[vl] = '\0';
        at += 1u + DEVUI_FW_VERSION_MAX;
        a->size = devui_get_u32(at);
        memcpy(a->sha256, at + 4, 32);
        a->release = devui_get_u32(at + 36);
    }
}

/* the entry the record r keeps for the attachment name, or NULL */
static const devui_ota_ax_info_t *ax_rec_find(const devui_ota_axrec_t *r, const char *name, size_t len)
{
    uint8_t i;
    if (r->release == 0u) {
        return NULL;
    }
    for (i = 0; i < r->n && i < DEVUI_FW_ATTACH_MAX; i++) {
        if (strlen(r->a[i].name) == len && memcmp(r->a[i].name, name, len) == 0) {
            return &r->a[i];
        }
    }
    return NULL;
}

/* the SHA-256 the record r keeps for the attachment name, or NULL */
static const uint8_t *ax_rec_sha(const devui_ota_axrec_t *r, const char *name, size_t len)
{
    const devui_ota_ax_info_t *a = ax_rec_find(r, name, len);
    if (a != NULL) {
        return a->sha256;
    }
    return NULL;
}

/* FW_LAST (§13m.1): the outcome of the last OTA taken, kept and sent in every HELLO until another offer is taken;
 * owed: it is also sent once as a FW_STATUS at the next HELLO_ACK (an outcome seen at the boot) */
static void set_last(devui_ota_t *e, uint32_t release, uint8_t state, uint8_t error, bool owed)
{
    lock(e); /* the HELLO reads it from the SDK's task while the download's may write it */
    e->has_last = release != 0u;
    devui_put_u32(e->last, release);
    e->last[4] = state;
    e->last[5] = error;
    e->last_owed = owed && e->has_last;
    unlock(e);
    save_last(e);
}

/* the brake (lesson 6): three failures in a row of one release, or one reversion, suspend it */
static void brake_fail(devui_ota_t *e, uint32_t release)
{
    if (e->brake_release != release) {
        e->brake_release = release;
        e->brake_fails = 0;
        e->brake_suspended = false;
    }
    if (e->brake_fails < 255u) {
        e->brake_fails++;
    }
    if (e->brake_fails >= BRAKE_FAILS) {
        e->brake_suspended = true;
        logm(e, DEVUI_LOG_WARN, DEVUI_STR("ota: three failures in a row: this release is suspended on this board"));
    }
    save_brake(e);
}

static void brake_suspend(devui_ota_t *e, uint32_t release)
{
    e->brake_release = release;
    e->brake_suspended = true;
    save_brake(e);
}

/* a FW_STATUS to send, in order, from the SDK's task (pump); with the lock held */
static void push(devui_ota_t *e, const devui_fw_status_t *s, bool owed)
{
    if (e->qn >= DEVUI_OTA_QUEUE) {
        logm(e, DEVUI_LOG_WARN, DEVUI_STR("ota: the FW_STATUS queue is full: one dropped (the FW_LAST tells it)"));
        return;
    }
    e->q[e->qn].s = *s;
    e->q[e->qn].owed = owed;
    e->qn++;
}

static void push_state(devui_ota_t *e, uint32_t release, uint8_t state, uint8_t reason_or_error, bool has_detail,
                       uint32_t detail, uint32_t retry)
{
    devui_fw_status_t s;
    memset(&s, 0, sizeof s);
    s.release = release;
    s.state = state;
    if (state == DEVUI_FW_REFUSED) {
        s.reason = reason_or_error;
        s.retry_after_ms = retry;
    } else {
        s.error = reason_or_error;
    }
    s.has_detail = has_detail;
    s.detail = detail;
    push(e, &s, false);
}

static bool channel(const devui_ota_t *e)
{
    return e->offer.mode == DEVUI_FW_MODE_CHANNEL;
}

/* --- the slot, through the port (devui_fw_sink_t) ----------------------------------------------------------------- */

static int32_t sink_begin(void *ctx, uint32_t n)
{
    devui_ota_t *e = (devui_ota_t *)ctx;
    return e->port.begin(e->port.ctx, n);
}

static int32_t sink_write(void *ctx, const uint8_t *d, size_t n)
{
    devui_ota_t *e = (devui_ota_t *)ctx;
    return e->port.write(e->port.ctx, d, n);
}

static void sink_hb(void *ctx)
{
    devui_ota_t *e = (devui_ota_t *)ctx;
    e->port.hash_begin(e->port.ctx);
}

static void sink_hu(void *ctx, const uint8_t *d, size_t n)
{
    devui_ota_t *e = (devui_ota_t *)ctx;
    e->port.hash_update(e->port.ctx, d, n);
}

static void sink_he(void *ctx, uint8_t out[32])
{
    devui_ota_t *e = (devui_ota_t *)ctx;
    e->port.hash_end(e->port.ctx, out);
}

/* --- the end of a download ---------------------------------------------------------------------------------------- */

/* falhou (§13m.3): the slot dropped, the mark ota_em_curso gone, the brake counts, FW_LAST and FW_STATUS. The board
 * stays on the image it had. From the task that drives the bytes (the SDK's in the channel mode, the download's in the
 * URL mode). */
static void fail(devui_ota_t *e, uint8_t error, bool has_detail, uint32_t detail)
{
    uint32_t release = e->offer.release;
    /* also after the port's end: the image was not promoted (fail never follows a set_boot that worked), and on the
     * ESP8266 the Updater still holds it, which its own end would stage for the eboot (the ESP-IDF's abort is a no-op
     * once esp_ota_end ran) */
    bool in_ax = e->stage < e->ax_n;
    if (e->pipe.writing) {
        e->port.abort(e->port.ctx);
    }
    if (e->ax_open) {
        e->ax_open = false; /* the app's attempt given up (1.8.0): its one ax_end */
        (void)e->hooks.ax_end(e->hooks.ctx, false);
    }
    devui_fw_pipe_abort(&e->pipe); /* the stream's SHA-256 left open by a failure in the middle */
    devui_fw_ax_pipe_abort(&e->axp);
    e->ended = true;
    save_doing(e, 0);
    brake_fail(e, release);
    set_last(e, release, DEVUI_FW_FAILED, error, false);
    if (in_ax) {
        /* the TEXT says which attachment (1.7.0; §13m.3: the same errors, the name in the text). The partition it was
         * writing has no header: empty, and the next attempt chooses again */
        static const char pre[] = "anexo ";
        size_t n = e->ax[e->stage].a.name_len;
        memcpy(e->fail_text, pre, sizeof pre - 1u);
        memcpy(e->fail_text + sizeof pre - 1u, e->ax[e->stage].a.name, n);
        e->fail_text[sizeof pre - 1u + n] = '\0';
        logm(e, DEVUI_LOG_WARN, DEVUI_STR("ota: an attachment of the release failed"));
    }
    logm(e, DEVUI_LOG_WARN, DEVUI_STR("ota: the update failed; the board stays on the image it had (FW_STATUS falhou)"));
    lock(e);
    e->phase = DEVUI_OTA_IDLE;
    e->stage_owed = false;
    {
        uint8_t before = e->qn;
        push_state(e, release, DEVUI_FW_FAILED, error, has_detail, detail, 0);
        in_ax = in_ax && e->qn > before; /* the queue full dropped it: the text goes on no other status */
    }
    if (in_ax) {
        e->q[e->qn - 1u].s.text = e->fail_text;
    }
    unlock(e);
}

/* --- an attachment's partition, through the port (1.7.0) --------------------------------------------------------- */

/* an attachment as the app sees it, from its signed header (the download) */
static void ax_info_of_header(const devui_fw_ax_header_t *h, devui_ota_ax_info_t *out)
{
    memset(out, 0, sizeof *out);
    memcpy(out->name, h->name, h->name_len);
    memcpy(out->version, h->version, h->version_len);
    out->size = h->image_size;
    memcpy(out->sha256, h->image_sha256, 32);
    out->release = h->release;
}

/* an attachment as the app sees it, from the offer's entry */
static void ax_info_of_entry(const devui_fw_attach_t *a, uint32_t release, devui_ota_ax_info_t *out)
{
    memset(out, 0, sizeof *out);
    memcpy(out->name, a->name, a->name_len);
    memcpy(out->version, a->version, a->version_len);
    out->size = a->size;
    memcpy(out->sha256, a->sha256, 32);
    out->release = release;
}

static int32_t ax_sink_begin(void *ctx, uint32_t n)
{
    devui_ota_t *e = (devui_ota_t *)ctx;
    const devui_ota_ax_t *x = &e->ax[e->stage];
    if (x->dest) {
        /* the app's (1.8.0): the header already checked, its fields to the app */
        devui_ota_ax_info_t a;
        int32_t rc;
        ax_info_of_header(&e->axp.hdr, &a);
        rc = e->hooks.ax_begin(e->hooks.ctx, &a);
        if (rc == 0) {
            e->ax_open = true;
            e->ax_off = 0;
        }
        return rc;
    }
    return e->port.ax_begin(e->port.ctx, x->a.name, x->slot, n);
}

static int32_t ax_sink_write(void *ctx, const uint8_t *d, size_t n)
{
    devui_ota_t *e = (devui_ota_t *)ctx;
    if (e->ax[e->stage].dest) {
        int32_t rc = e->hooks.ax_write(e->hooks.ctx, e->ax_off, d, n);
        if (rc == 0) {
            e->ax_off += (uint32_t)n;
        }
        return rc;
    }
    return e->port.ax_write(e->port.ctx, d, n);
}

#define PROMOTE_YIELD_EVERY (32u * 1024u)

/* the core to the other tasks, between the passes over the image and in the read back (1.3.0) */
static void yield_core(devui_ota_t *e)
{
    if (e->port.yield != NULL) {
        e->port.yield(e->port.ctx);
    }
}

/* After the end (firmware-1.md §6, lesson 4): the IDF's validation, the slot read again and its SHA-256 against the
 * header, the Ed25519 of the header kept in the RAM once more; only then the promotion, and pronta. The floor does not
 * move: it rises at the confirmation. */
static void promote(devui_ota_t *e)
{
    uint8_t buf[256], h[32], msg[DEVUI_FW_SIGNED_MSG_LEN];
    uint32_t size = e->pipe.hdr.image_size, off = 0, since = 0;
    int32_t rc = e->port.end(e->port.ctx);
    e->ended = true;
    if (rc != 0) {
        fail(e, DEVUI_FW_E_IMAGE, true, (uint32_t)rc);
        return;
    }
    /* each pass over the image holds the core for its whole length (the IDF's esp_image_verify in the end and again in
     * the set_boot): the other tasks run between them (1.3.0, the P4's 4.3 MB and the task watchdog of 5 s) */
    yield_core(e);
    if (e->port.read_sha256 != NULL) {
        rc = e->port.read_sha256(e->port.ctx, size, h); /* in blocks of 4 KB, yielding every 32 KB */
        if (rc != 0) {
            fail(e, DEVUI_FW_E_FLASH, true, (uint32_t)rc);
            return;
        }
    } else {
        e->port.hash_begin(e->port.ctx);
        while (off < size) {
            size_t n = size - off < sizeof buf ? (size_t)(size - off) : sizeof buf;
            rc = e->port.read(e->port.ctx, off, buf, n);
            if (rc != 0) {
                e->port.hash_end(e->port.ctx, h);
                fail(e, DEVUI_FW_E_FLASH, true, (uint32_t)rc);
                return;
            }
            e->port.hash_update(e->port.ctx, buf, n);
            off += (uint32_t)n;
            since += (uint32_t)n;
            if (since >= PROMOTE_YIELD_EVERY) {
                since = 0;
                yield_core(e);
            }
        }
        e->port.hash_end(e->port.ctx, h);
    }
    yield_core(e);
    if (memcmp(h, e->pipe.hdr.image_sha256, 32) != 0) {
        logm(e, DEVUI_LOG_ERROR, DEVUI_STR("ota: the slot read again does not give the header's SHA-256: not promoted"));
        fail(e, DEVUI_FW_E_HASH, false, 0);
        return;
    }
    devui_fw_signed_message(e->pipe.head, msg);
    if (!devui_fw_ed25519_verify(&e->hal.crypto, e->cfg.keys[e->pipe.key], msg, sizeof msg, e->pipe.hdr.signature)) {
        fail(e, DEVUI_FW_E_SIGNATURE, false, 0);
        return;
    }
    memset(e->pend_id, 0, sizeof e->pend_id);
    if (e->port.slot_id != NULL) {
        (void)e->port.slot_id(e->port.ctx, e->pend_id);
    }
    /* the record of the promotion before the promotion, and the mark ota_em_curso cleared only after it: a cut of power
     * between the two never leaves the new image running with no record (its floor would never rise, its aplicada
     * never go), and the boot tells the cases apart by the image running (devui_ota_init) */
    e->pend_release = e->offer.release;
    e->pend_secver = e->pipe.hdr.security_version;
    save_pend(e);
    if (e->ax_on) {
        /* the attachments of this release (1.7.0), all written and checked: the image promoted finds them by this */
        uint8_t i;
        memset(&e->axpend, 0, sizeof e->axpend);
        e->axpend.release = e->offer.release;
        e->axpend.n = e->ax_n;
        for (i = 0; i < e->ax_n; i++) {
            ax_info_of_entry(&e->ax[i].a, e->offer.release, &e->axpend.a[i]);
        }
        if (e->run_matches && e->run_release != 0u && e->axrun.release == e->run_release) {
            /* (1.8.0) the attachments of the image running this release does not bring: the new image still
             * expects them (a release of the app alone leaves the coprocessor as it is) */
            uint8_t k;
            for (k = 0; k < e->axrun.n; k++) {
                const devui_ota_ax_info_t *old = &e->axrun.a[k];
                if (ax_rec_find(&e->axpend, old->name, strlen(old->name)) != NULL) {
                    continue;
                }
                if (e->axpend.n >= DEVUI_FW_ATTACH_MAX) {
                    logm(e, DEVUI_LOG_WARN,
                         DEVUI_STR("ota: the record holds 4 attachments: one of the image before is not kept"));
                    break;
                }
                e->axpend.a[e->axpend.n++] = *old;
            }
        } else if (e->axrun.release != 0u) {
            /* (1.8.0, the review) the image running was flashed by cable: the confirmed release's record is not its
             * own, and neither the way back (devui_ota_attachment_info, before) nor what to keep */
            lock(e);
            memset(&e->axrun, 0, sizeof e->axrun);
            unlock(e);
            save_ax(e, KEY_AXRUN, &e->axrun);
        }
        save_ax(e, KEY_AXPEND, &e->axpend);
    }
    yield_core(e); /* the set_boot verifies the whole image once more */
    rc = e->port.set_boot(e->port.ctx);
    if (rc != 0) {
        e->pend_release = 0;
        save_pend(e);
        fail(e, DEVUI_FW_E_FLASH, true, (uint32_t)rc);
        return;
    }
    save_doing(e, 0);
    set_last(e, e->offer.release, DEVUI_FW_READY, 0, false);
    logm(e, DEVUI_LOG_INFO, DEVUI_STR("ota: the image was verified again and promoted (FW_STATUS pronta)"));
    lock(e);
    e->phase = DEVUI_OTA_PROMOTED;
    push_state(e, e->offer.release, DEVUI_FW_READY, 0, false, 0, 0);
    unlock(e);
}

static void complete(devui_ota_t *e)
{
    uint8_t err = devui_fw_pipe_finish(&e->pipe);
    if (err != 0u) {
        fail(e, err, false, 0);
        return;
    }
    promote(e);
}

/* --- the attachments' stages (1.7.0; firmware-1.md §10) ------------------------------------------------------------ */

/* the stage under way ended (written and checked, or already here): its artifact counted whole, and the next one's
 * download owed to the SDK's task, which starts it once the port's task of this one has closed */
static void stage_next(devui_ota_t *e, uint64_t artifact)
{
    lock(e);
    e->before += artifact;
    e->received = e->before;
    e->stage++;
    e->stage_done = true;
    e->stage_owed = true;
    unlock(e);
}

/* an attachment's artifact ended whole (§10.5): the partition read again and its SHA-256, the Ed25519 once more, and
 * only then its header, the last write; or nothing, when the image was already here */
static void ax_complete(devui_ota_t *e)
{
    const devui_ota_ax_t *x = &e->ax[e->stage];
    uint8_t h[32], msg[DEVUI_FW_AX_SIGNED_MSG_LEN];
    uint8_t err = devui_fw_ax_pipe_finish(&e->axp);
    int32_t rc;
    if (err != 0u) {
        fail(e, err, false, 0);
        return;
    }
    if (!e->axp.done_have && x->dest) {
        /* the app's (1.8.0): the stream's SHA-256 matched (the pipe's finish); the signature once more, then the app
         * keeps it. Nothing to read back: the bytes are the app's */
        devui_fw_ax_signed_message(e->axp.head, msg);
        if (!devui_fw_ed25519_verify(&e->hal.crypto, e->cfg.keys[e->axp.key], msg, sizeof msg, e->axp.hdr.signature)) {
            fail(e, DEVUI_FW_E_SIGNATURE, false, 0);
            return;
        }
        e->ax_open = false;
        rc = e->hooks.ax_end(e->hooks.ctx, true);
        if (rc != 0) {
            fail(e, DEVUI_FW_E_FLASH, true, (uint32_t)rc);
            return;
        }
        logm(e, DEVUI_LOG_INFO, DEVUI_STR("ota: an attachment was handed whole to the app"));
    } else if (!e->axp.done_have) {
        yield_core(e);
        rc = e->port.ax_read_sha256(e->port.ctx, e->axp.hdr.image_size, h);
        if (rc != 0) {
            fail(e, DEVUI_FW_E_FLASH, true, (uint32_t)rc);
            return;
        }
        yield_core(e);
        if (memcmp(h, e->axp.hdr.image_sha256, 32) != 0) {
            logm(e, DEVUI_LOG_ERROR, DEVUI_STR("ota: the attachment's partition read again does not give its SHA-256"));
            fail(e, DEVUI_FW_E_HASH, false, 0);
            return;
        }
        devui_fw_ax_signed_message(e->axp.head, msg);
        if (!devui_fw_ed25519_verify(&e->hal.crypto, e->cfg.keys[e->axp.key], msg, sizeof msg, e->axp.hdr.signature)) {
            fail(e, DEVUI_FW_E_SIGNATURE, false, 0);
            return;
        }
        rc = e->port.ax_commit(e->port.ctx, e->axp.head);
        if (rc != 0) {
            fail(e, DEVUI_FW_E_FLASH, true, (uint32_t)rc);
            return;
        }
        logm(e, DEVUI_LOG_INFO, DEVUI_STR("ota: an attachment was written and checked again"));
    }
    stage_next(e, (uint64_t)DEVUI_FW_AX_HEADER_LEN + x->a.size);
}

/* the download of the stage under way (the SDK's task, or the offer's accept): an attachment through its pipe into
 * its partition, or the app's artifact; the URLs wait in the url_buf */
static void start_stage(devui_ota_t *e)
{
    const uint8_t *url;
    uint16_t len;
    int32_t rc;
    lock(e);
    e->stage_done = false;
    e->stage_owed = false;
    e->last_byte_at = now_ms(e);
    unlock(e);
    if (e->stage < e->ax_n) {
        devui_ota_ax_t *x = &e->ax[e->stage];
        devui_fw_ax_board_t b;
        devui_fw_sink_t k;
        memset(&b, 0, sizeof b);
        b.keys = e->cfg.keys;
        b.n_keys = e->cfg.n_keys;
        b.release = e->offer.release;
        b.entry = &x->a;
        b.capacity = x->capacity;
        b.have = x->have;
        k.begin = ax_sink_begin;
        k.write = ax_sink_write;
        k.hash_begin = sink_hb;
        k.hash_update = sink_hu;
        k.hash_end = sink_he;
        k.ctx = e;
        devui_fw_ax_pipe_init(&e->axp, &e->hal.crypto, &b, &k);
        url = e->cfg.url_buf + x->url_at;
        len = x->a.url_len;
    } else {
        url = e->cfg.url_buf + e->url_at;
        len = e->url_len;
    }
    rc = e->port.url_start(e->port.ctx, (const char *)url, len);
    if (rc != 0) {
        fail(e, DEVUI_FW_E_MEMORY, true, (uint32_t)rc);
    }
}

/* The partition an attachment goes to (§10.6): the one that already holds its image; else one that does not hold the
 * attachment of the release confirmed, the empty first; with one partition only, it. False with none, or with no room. */
static bool choose_slot(devui_ota_t *e, devui_ota_ax_t *x)
{
    uint8_t raw[DEVUI_FW_AX_HEADER_LEN], sha[2][32];
    uint32_t cap[2] = {0, 0}, size[2] = {0, 0};
    bool exists[2], valid[2];
    const uint8_t *keep = ax_rec_sha(&e->axrun, x->a.name, x->a.name_len);
    devui_fw_ax_header_t h;
    int pick = -1;
    uint8_t s;
    for (s = 0; s < 2u; s++) {
        exists[s] = e->port.ax_slot(e->port.ctx, x->a.name, s, &cap[s], raw) == 0;
        valid[s] = exists[s] && devui_fw_ax_header_read(raw, &h) == 0u && h.name_len == x->a.name_len &&
                   memcmp(h.name, x->a.name, h.name_len) == 0;
        if (valid[s]) {
            memcpy(sha[s], h.image_sha256, 32);
            size[s] = h.image_size;
        }
    }
    for (s = 0; s < 2u; s++) {
        if (valid[s] && size[s] == x->a.size && memcmp(sha[s], x->a.sha256, 32) == 0 && cap[s] >= x->a.size) {
            x->slot = s;
            x->capacity = cap[s];
            x->have = true; /* the header still comes, to prove the release's binding (§10.4) */
            return true;
        }
    }
    for (s = 0; s < 2u && pick < 0; s++) {
        if (exists[s] && !valid[s]) {
            pick = s;
        }
    }
    for (s = 0; s < 2u && pick < 0; s++) {
        if (exists[s] && (keep == NULL || memcmp(sha[s], keep, 32) != 0)) {
            pick = s;
        }
    }
    for (s = 0; s < 2u && pick < 0; s++) {
        if (exists[s]) {
            pick = s; /* one partition (or both with the confirmed one's image): over it, with no copy to go back to */
        }
    }
    if (pick < 0 || cap[pick] < x->a.size) {
        return false;
    }
    x->slot = (uint8_t)pick;
    x->capacity = cap[pick];
    x->have = false;
    return true;
}

/* The attachments of an offer (1.7.0), before it is accepted: each read, its URL (and the app's) into the url_buf, its
 * partition chosen. 0, or espaco (§13m.3): no attachments on this board, no room for the URLs, a partition missing or
 * too small. */
static uint8_t ax_plan(devui_ota_t *e, const devui_fw_offer_t *o)
{
    devui_fw_attach_t a[DEVUI_FW_ATTACH_MAX];
    uint8_t n = 0, i;
    size_t at;
    e->ax_n = 0;
    e->ax_total = 0;
    if (o->n_attach == 0u) {
        return 0;
    }
    if (!e->ax_on || o->mode != DEVUI_FW_MODE_URL || !devui_fw_attach_read(o->attach, o->attach_len, a, &n) ||
        o->url == NULL || o->url_len > e->cfg.url_buf_len) {
        logm(e, DEVUI_LOG_WARN, DEVUI_STR("ota: an offer with attachments this board does not take (espaco)"));
        return DEVUI_FW_R_SPACE;
    }
    memcpy(e->cfg.url_buf, o->url, o->url_len);
    e->url_at = 0;
    e->url_len = o->url_len;
    at = o->url_len;
    for (i = 0; i < n; i++) {
        devui_ota_ax_t *x = &e->ax[i];
        if (a[i].url_len > e->cfg.url_buf_len - at) {
            logm(e, DEVUI_LOG_WARN, DEVUI_STR("ota: the offer's URLs do not fit the url_buf (espaco)"));
            return DEVUI_FW_R_SPACE;
        }
        memcpy(e->cfg.url_buf + at, a[i].url, a[i].url_len);
        x->a = a[i];
        x->a.url = NULL;
        x->url_at = (uint16_t)at;
        at += a[i].url_len;
        x->dest = false;
        if (e->hooks.ax_capacity != NULL) {
            uint32_t cap = e->hooks.ax_capacity(e->hooks.ctx, x->a.name);
            if (cap > 0u) {
                /* the app's (1.8.0): no partition */
                devui_ota_ax_info_t info;
                if (cap < x->a.size) {
                    logm(e, DEVUI_LOG_WARN,
                         DEVUI_STR("ota: the app has no room for an attachment of the offer (espaco)"));
                    return DEVUI_FW_R_SPACE;
                }
                ax_info_of_entry(&x->a, o->release, &info);
                x->dest = true;
                x->slot = 0;
                x->capacity = cap;
                x->have = e->hooks.ax_have != NULL && e->hooks.ax_have(e->hooks.ctx, &info);
                e->ax_total += (uint64_t)DEVUI_FW_AX_HEADER_LEN + a[i].size;
                continue;
            }
        }
        if (e->port.ax_slot == NULL || !choose_slot(e, x)) {
            logm(e, DEVUI_LOG_WARN, DEVUI_STR("ota: no partition, or no room, for an attachment of the offer (espaco)"));
            return DEVUI_FW_R_SPACE;
        }
        {
            /* two attachments never in one partition (c6 and c6_0 both find c6_0): the second would write over the
             * first. The partition by its first header bytes' place: the port's (name, slot) of each */
            uint8_t j;
            for (j = 0; j < i; j++) {
                if (!e->ax[j].dest && e->port.ax_same != NULL
                        ? e->port.ax_same(e->port.ctx, e->ax[j].a.name, e->ax[j].slot, x->a.name, x->slot)
                        : false) {
                    logm(e, DEVUI_LOG_WARN, DEVUI_STR("ota: two attachments of the offer in one partition (espaco)"));
                    return DEVUI_FW_R_SPACE;
                }
            }
        }
        e->ax_total += (uint64_t)DEVUI_FW_AX_HEADER_LEN + a[i].size;
    }
    e->ax_n = n;
    return 0;
}

/* n artifact bytes, from whichever mode; 0 or the error that ended it (already told); with attachments, also
 * DEVUI_FW_AX_HAVE: the attachment is already here, the port stops this download */
static uint8_t take(devui_ota_t *e, const uint8_t *data, size_t n)
{
    uint8_t err;
    uint64_t total;
    if (e->stage < e->ax_n) {
        const devui_ota_ax_t *x = &e->ax[e->stage];
        err = devui_fw_ax_pipe_feed(&e->axp, data, n);
        lock(e);
        e->received += n;
        e->last_byte_at = now_ms(e);
        e->stalls = 0;
        unlock(e);
        if (err == DEVUI_FW_AX_HAVE) {
            logm(e, DEVUI_LOG_INFO, DEVUI_STR("ota: the attachment is already here: its signed header checked, the "
                                              "download stopped"));
            stage_next(e, (uint64_t)DEVUI_FW_AX_HEADER_LEN + x->a.size);
        } else if (err != 0u) {
            fail(e, err, err == DEVUI_FW_E_FLASH, (uint32_t)e->axp.detail);
        }
        return err;
    }
    err = devui_fw_pipe_feed(&e->pipe, data, n);
    total = devui_fw_pipe_total(&e->pipe);
    lock(e);
    e->received += n;
    if (total != 0u) {
        e->total = e->ax_total + total;
    }
    e->last_byte_at = now_ms(e);
    e->stalls = 0;
    unlock(e);
    if (err != 0u) {
        /* the FW_DETAIL: the platform's code of a flash error, the board's revision of a refusal by the image's range
         * (step 9: the envelope's chip is the board's) */
        fail(e, err,
             err == DEVUI_FW_E_FLASH ||
                 (err == DEVUI_FW_E_CHIP && e->board.rev_known && e->pipe.hdr.chip == e->board.chip),
             (uint32_t)e->pipe.detail);
    }
    return err;
}

/* --- what goes to the cloud (the SDK's task) ---------------------------------------------------------------------- */

static uint32_t window(const devui_ota_t *e)
{
    uint32_t frame;
    if (e->cfg.window != 0u) {
        return e->cfg.window;
    }
    frame = e->conn != NULL ? e->conn->cfg.max_rx_frame : 1024u;
    if (frame > 0xFFFFu) {
        frame = 0xFFFFu;
    }
    return 4u * (frame > 16u ? frame - 16u : 1u); /* 4 pieces (§13m.4): 4,032 B with 1,024 */
}

static void progress(devui_ota_t *e, uint64_t now)
{
    uint64_t rec, total;
    uint8_t pct, buf[64];
    devui_fw_status_t s;
    size_t len;
    lock(e);
    rec = e->received;
    total = e->total; /* the pipe is the download task's: its size read under the lock */
    unlock(e);
    if (rec == 0u) {
        return;
    }
    if (total == 0u) {
        total = (uint64_t)DEVUI_FW_HEADER_LEN + e->offer.size;
    }
    pct = (uint8_t)(rec >= total ? 100u : rec * 100u / total);
    /* the pace (§13m.3): the first with the first byte; then 10 points past the last, or 5 s and a change; never two in
     * less than 1 s */
    if (e->pct_sent && !(now - e->pct_at >= 1000u &&
                         (pct >= (unsigned)e->last_pct + 10u || (now - e->pct_at >= 5000u && pct != e->last_pct)))) {
        return;
    }
    memset(&s, 0, sizeof s);
    s.release = e->offer.release;
    s.state = DEVUI_FW_DOWNLOADING;
    s.progress = pct;
    len = devui_fw_status_payload(&s, buf, sizeof buf);
    if (devui_conn_fw_status(e->conn, buf, len) == DEVUI_OK) { /* the quota refused: skipped, the next takes it */
        e->pct_sent = true;
        e->last_pct = pct;
        e->pct_at = now;
    }
}

/* the FW_STATUS held, in order (one the quota refuses waits, never lost), then the FW_WANT owed, then the progress */
static void pump(devui_ota_t *e, uint64_t now)
{
    uint8_t buf[200];
    if (!e->link_up || e->conn == NULL) {
        return;
    }
    for (;;) {
        devui_ota_item_t it;
        size_t len;
        lock(e);
        if (e->qn == 0u) {
            unlock(e);
            break;
        }
        it = e->q[0];
        unlock(e);
        len = devui_fw_status_payload(&it.s, buf, sizeof buf);
        if (len != 0u && devui_conn_fw_status(e->conn, buf, len) != DEVUI_OK) {
            return; /* the quota or the backlog: the next tick */
        }
        lock(e);
        if (e->qn > 0u) {
            memmove(&e->q[0], &e->q[1], (size_t)(e->qn - 1u) * sizeof e->q[0]);
            e->qn--;
        }
        unlock(e);
        if (it.owed && e->last_owed) {
            e->last_owed = false;
            save_last(e);
        }
    }
    if (e->phase == DEVUI_OTA_DOWNLOADING && channel(e) && e->want_owed) {
        if (devui_conn_fw_want(e->conn, e->offer.release, e->ch_next, window(e)) == DEVUI_OK) {
            e->want_owed = false;
            e->want_at = e->ch_next;
        }
    }
    if (e->phase == DEVUI_OTA_DOWNLOADING) {
        progress(e, now);
    }
}

/* --- the offer (§13m.2) ------------------------------------------------------------------------------------------- */

static bool key_known(const devui_ota_t *e, const uint8_t id[8])
{
    uint8_t i;
    for (i = 0; i < e->cfg.n_keys; i++) {
        if (memcmp(e->key_ids[i], id, 8) == 0) {
            return true;
        }
    }
    return false;
}

static void accept(devui_ota_t *e, const devui_fw_offer_t *o, const devui_ota_platform_t *pl)
{
    devui_fw_sink_t sink;
    uint64_t now = now_ms(e);
    lock(e); /* devui_ota_read_progress reads it from the app's task */
    e->offer = *o;
    e->offer.url = NULL;
    unlock(e);
    e->offer.url_len = 0;
    e->offer.attach = NULL; /* into the payload, gone after the call; the entries live in e->ax */
    e->offer.attach_len = 0;
    e->board.keys = e->cfg.keys;
    e->board.n_keys = e->cfg.n_keys;
    e->board.chip = e->cfg.chip;
    e->board.floor = e->floor;
    e->board.space = pl->space;
    e->board.offer = &e->offer;
    e->board.rev_known = e->cfg.chip_rev_known;
    e->board.rev = e->cfg.chip_rev;
    sink.begin = sink_begin;
    sink.write = sink_write;
    sink.hash_begin = sink_hb;
    sink.hash_update = sink_hu;
    sink.hash_end = sink_he;
    sink.ctx = e;
    devui_fw_pipe_init(&e->pipe, &e->hal.crypto, &e->board, &sink);
    e->ended = false;
    e->ch_next = 0;
    e->want_at = 0;
    e->want_owed = channel(e);
    e->pct_sent = false;
    e->ready_asked = false;
    e->restart_at = 0;
    save_doing(e, o->release);              /* the mark ota_em_curso, before the first byte */
    set_last(e, 0, 0, 0, false);            /* FW_LAST goes until another offer is taken (§13m.1) */
    lock(e);
    e->received = 0;
    /* all the release's artifacts (1.7.0: the attachments first, the app last, firmware-1.md §10.6) */
    e->total = e->ax_total + (uint64_t)DEVUI_FW_HEADER_LEN + o->size;
    e->before = 0;
    e->stage = 0;
    e->stage_done = false;
    e->stage_owed = false;
    e->last_byte_at = now;
    e->stalls = 0;
    e->phase = DEVUI_OTA_DOWNLOADING;
    push_state(e, o->release, DEVUI_FW_ACCEPTED, 0, false, 0, 0);
    unlock(e);
    logm(e, DEVUI_LOG_INFO, DEVUI_STR("ota: offer accepted (FW_STATUS aceitou)"));
    if (!channel(e) && e->ax_n > 0u) {
        start_stage(e); /* the first attachment; the URLs wait in the url_buf (ax_plan) */
    } else if (!channel(e)) {
        int32_t rc = e->port.url_start(e->port.ctx, (const char *)o->url, o->url_len);
        if (rc != 0) {
            fail(e, DEVUI_FW_E_MEMORY, true, (uint32_t)rc); /* the download's task or its TLS did not start */
        }
    }
}

static void on_offer(devui_ota_t *e, const uint8_t *payload, size_t len)
{
    devui_fw_offer_t o;
    devui_ota_platform_t pl;
    devui_ota_phase_t phase;
    uint8_t reason = 0;
    uint32_t retry = 0;
    bool mode_ok;
    bool planned = false; /* ax_plan ran: the plan (e->ax, the url_buf) is this offer's, never a download's under way */
    if (!devui_fw_offer_read(payload, len, &o)) {
        return; /* the receiver let it down whole: never */
    }
    memset(&pl, 0, sizeof pl);
    e->port.state(e->port.ctx, &pl);
    lock(e);
    phase = e->phase;
    unlock(e);
    mode_ok = (o.mode == DEVUI_FW_MODE_URL && (e->cfg.modes & DEVUI_FW_CAP_URL) != 0u) ||
              (o.mode == DEVUI_FW_MODE_CHANNEL && (e->cfg.modes & DEVUI_FW_CAP_CHANNEL) != 0u);
    /* the reasons of §13m.3, in their order */
    if (phase == DEVUI_OTA_DOWNLOADING || phase == DEVUI_OTA_PROMOTED || pl.promoted) {
        reason = DEVUI_FW_R_BUSY; /* the slot is the OTA's (lesson 5); the one before goes on */
    } else if (o.mode == DEVUI_FW_MODE_URL && mode_ok && e->port.url_busy != NULL && e->port.url_busy(e->port.ctx)) {
        /* the download task of the OTA before still closes its TLS: no failure of this release (it would count in the
         * brake, D-OTA23), but busy, which the cloud offers again after it (§13m.3) */
        reason = DEVUI_FW_R_BUSY;
    } else if (phase == DEVUI_OTA_CONFIRMING || pl.pending_verify) {
        reason = DEVUI_FW_R_PENDING;
    } else if (e->run_matches && e->run_release == o.release) {
        lock(e);
        push_state(e, o.release, DEVUI_FW_APPLIED, 0, false, 0, 0); /* it is the one running, confirmed */
        unlock(e);
        return;
    } else if (!mode_ok) {
        reason = DEVUI_FW_R_MODE;
    } else if (!key_known(e, o.key_id)) {
        reason = DEVUI_FW_R_KEY;
    } else if (o.security_version < e->floor) {
        reason = DEVUI_FW_R_DOWNGRADE;
    } else if (o.size > pl.space) {
        reason = DEVUI_FW_R_SPACE;
    } else if ((planned = true, reason = ax_plan(e, &o)) != 0u) {
        /* the attachments (1.7.0): a partition missing or too small, or none on this board: espaco too */
    } else if (e->brake_suspended && e->brake_release == o.release) {
        reason = DEVUI_FW_R_SUSPENDED;
    } else if (e->hooks.on_offer != NULL) {
        int r = e->hooks.on_offer(e->hooks.ctx, &o, &retry);
        reason = r == DEVUI_OTA_ACCEPT ? 0u : r == DEVUI_OTA_DEFER ? (uint8_t)DEVUI_FW_R_DEFERRED : (uint8_t)DEVUI_FW_R_APP;
    }
    if (reason != 0u) {
        if (planned) {
            e->ax_n = 0; /* what ax_plan read is not this board's download; a busy refusal leaves the one under way */
        }
        lock(e);
        push_state(e, o.release, DEVUI_FW_REFUSED, reason, false, 0, reason == DEVUI_FW_R_DEFERRED ? retry : 0u);
        unlock(e);
        return;
    }
    accept(e, &o, &pl);
}

/* --- the confirmation (D-OTA5) ------------------------------------------------------------------------------------ */

static uint32_t confirm_ms(const devui_ota_t *e)
{
    return e->cfg.confirm_ms != 0u ? e->cfg.confirm_ms : 60000u;
}

static uint64_t deadline_ms(const devui_ota_t *e)
{
    return e->cfg.confirm_deadline_ms != 0u ? e->cfg.confirm_deadline_ms : 600000u;
}

/* D-OTA22: the deadline is to reconnect (the first HELLO_ACK of the new image, counted from the boot); reconnected
 * within it, the confirmation goes on past it, up to the cap, so an image that reconnects and never completes its 60 s
 * up (a connection that drops before each end) does not stay unconfirmed for ever */
static uint64_t confirm_limit(const devui_ota_t *e)
{
    uint64_t cap;
    if (!e->acked) {
        return deadline_ms(e);
    }
    cap = e->cfg.confirm_cap_ms != 0u ? e->cfg.confirm_cap_ms : 300000u;
    if (e->cfg.confirm_cap_ms == 0u && (uint64_t)confirm_ms(e) + 60000u > cap) {
        cap = (uint64_t)confirm_ms(e) + 60000u;
    }
    return deadline_ms(e) + cap;
}

/* the record of an image that runs confirmed: the floor, fw_run, the FW_LAST aplicada (owed: told at the next
 * connection), the brake and fw_pend cleared */
static void applied(devui_ota_t *e, uint32_t release, bool owed)
{
    if (e->pend_secver > e->floor) { /* the floor rises only here, never at the promotion (firmware-1.md §6) */
        e->floor = e->pend_secver;
        save_floor(e);
    }
    if (e->floor != 0u) {
        /* the floor with the ring of the image that confirmed (1.19.0); the floor of a board from before it gets its
         * ring here, at its first OTA */
        save_floor_ring(e);
    }
    {
        bool prev_moved = false;
        /* under the lock (1.8.0, the review): the app reads the records (devui_ota_attachment_info) from its tasks */
        lock(e);
        e->run_release = release;
        memcpy(e->run_id, e->pend_id, 32);
        e->run_matches = true;
        if (e->ax_on) {
            /* the attachments of the release confirmed (1.7.0): the ones never written over (firmware-1.md §10.6); the
             * one before (1.8.0), the way back: none when the image before was flashed by cable (its axrun cleared at
             * the promotion) */
            if (e->axrun.release != release) {
                e->axprev = e->axrun;
                prev_moved = true;
            }
            if (e->axpend.release == release) {
                e->axrun = e->axpend;
            } else {
                memset(&e->axrun, 0, sizeof e->axrun);
                e->axrun.release = release;
            }
        }
        unlock(e);
        save_run(e);
        if (prev_moved) {
            save_ax(e, KEY_AXPREV, &e->axprev);
        }
        if (e->ax_on) {
            save_ax(e, KEY_AXRUN, &e->axrun);
        }
    }
    set_last(e, release, DEVUI_FW_APPLIED, 0, owed);
    if (e->brake_release == release) {
        e->brake_fails = 0;
        e->brake_suspended = false;
        save_brake(e);
    }
    e->pend_release = 0;
    save_pend(e);
}

static void confirm(devui_ota_t *e)
{
    uint32_t release = e->pend_release;
    int32_t rc = e->port.mark_valid(e->port.ctx);
    if (rc != 0) {
        logm(e, DEVUI_LOG_WARN, DEVUI_STR("ota: the image could not be marked valid: trying once more"));
        rc = e->port.mark_valid(e->port.ctx);
    }
    if (rc != 0) {
        /* the image stays unconfirmed: neither the floor nor aplicada, and no revert by the SDK either; the bootloader
         * decides at the next boot (back to the image before: revertida 18, seen then; or this one again, which
         * confirms itself then, the record of the promotion kept) */
        logm(e, DEVUI_LOG_ERROR,
             DEVUI_STR("ota: the image could not be marked valid twice: falhou (flash); the bootloader decides at the "
                       "next boot"));
        if (release != 0u) {
            brake_fail(e, release);
            set_last(e, release, DEVUI_FW_FAILED, DEVUI_FW_E_FLASH, false);
        }
        lock(e);
        e->phase = DEVUI_OTA_IDLE;
        if (release != 0u) {
            push_state(e, release, DEVUI_FW_FAILED, DEVUI_FW_E_FLASH, true, (uint32_t)rc, 0);
        }
        unlock(e);
        return;
    }
    if (release != 0u) {
        applied(e, release, false);
    }
    logm(e, DEVUI_LOG_INFO, DEVUI_STR("ota: the new image confirmed itself (FW_STATUS aplicada)"));
    lock(e);
    e->phase = DEVUI_OTA_IDLE;
    if (release != 0u) {
        push_state(e, release, DEVUI_FW_APPLIED, 0, false, 0, 0);
    }
    unlock(e);
}

/* revertida (17, saude): the outcome kept and owed first, the release suspended, then the image before and a restart */
static void revert(devui_ota_t *e, uint8_t error)
{
    uint32_t release = e->pend_release;
    devui_ota_platform_t pl;
    memset(&pl, 0, sizeof pl);
    e->port.state(e->port.ctx, &pl);
    if (pl.valid) {
        /* the app confirmed the image itself in the meantime (its own esp_ota_mark_app_valid_cancel_rollback): a valid
         * image is never reverted, not even past the deadline with no connection, nor with is_healthy false (1.3.0) */
        logm(e, DEVUI_LOG_INFO,
             DEVUI_STR("ota: the new image was confirmed by the app in the meantime: aplicada, and no revert"));
        if (release != 0u) {
            applied(e, release, !e->link_up);
        }
        lock(e);
        e->phase = DEVUI_OTA_IDLE;
        if (release != 0u && e->link_up) {
            push_state(e, release, DEVUI_FW_APPLIED, 0, false, 0, 0);
        }
        unlock(e);
        return;
    }
    if (release != 0u) {
        set_last(e, release, DEVUI_FW_REVERTED, error, true);
        brake_suspend(e, release);
        e->pend_release = 0;
        save_pend(e);
    }
    logm(e, DEVUI_LOG_WARN, DEVUI_STR("ota: the new image did not confirm itself: back to the image before"));
    if (e->port.revert(e->port.ctx) != 0) { /* it restarts; back here only when it could not */
        logm(e, DEVUI_LOG_ERROR, DEVUI_STR("ota: the image before could not be restored; this one stays unconfirmed"));
    }
    lock(e);
    e->phase = DEVUI_OTA_IDLE;
    unlock(e);
}

/* --- the connection's hooks --------------------------------------------------------------------------------------- */

void devui_ota_hello_state(devui_ota_t *e, devui_fw_hello_t *out)
{
    devui_ota_platform_t pl;
    devui_ota_phase_t phase;
    memset(&pl, 0, sizeof pl);
    e->port.state(e->port.ctx, &pl);
    lock(e);
    phase = e->phase;
    unlock(e);
    memset(out, 0, sizeof *out);
    out->caps = DEVUI_FW_CAP_OTA | (e->cfg.modes & (DEVUI_FW_CAP_URL | DEVUI_FW_CAP_CHANNEL));
    if (pl.rollback && !e->no_rollback) { /* in doubt, off: the portal shows the board with no way back */
        out->caps |= DEVUI_FW_CAP_ROLLBACK;
    }
    if (pl.pending_verify || phase == DEVUI_OTA_CONFIRMING) {
        out->caps |= DEVUI_FW_CAP_PENDING_VERIFY;
    }
    if (pl.promoted || phase == DEVUI_OTA_PROMOTED) {
        out->caps |= DEVUI_FW_CAP_PROMOTED;
    }
    if (e->ax_on) {
        out->caps |= DEVUI_FW_CAP_ATTACH; /* 1.7.0: the release's attachments (FW_ATTACH) */
    }
    out->partition = e->hello_partition;
    memcpy(e->hello_partition, pl.partition, sizeof e->hello_partition);
    e->hello_partition[DEVUI_FW_PARTITION_MAX] = '\0';
    out->space = pl.space;
    out->key_ids = (const uint8_t(*)[8])e->key_ids;
    out->n_keys = e->cfg.n_keys;
    lock(e);
    out->has_release = e->run_matches && e->run_release != 0u;
    out->release = e->run_release;
    out->security_version = e->floor;
    out->has_last = e->has_last;
    memcpy(out->last, e->last, 6);
    unlock(e);
}

static bool hook_hello(void *ctx, uint8_t *p, size_t cap, size_t *used, bool longest)
{
    devui_ota_t *e = (devui_ota_t *)ctx;
    devui_fw_hello_t h;
    devui_ota_hello_state(e, &h);
    if (longest) { /* the longest the TLVs can be: the init's check of the transcript */
        static const uint8_t ids[DEVUI_FW_KEYS_MAX][8] = {{0}};
        h.partition = "0123456789abcdef";
        h.key_ids = ids;
        h.n_keys = DEVUI_FW_KEYS_MAX;
        h.has_release = true;
        h.release = 1;
        h.has_last = true;
    }
    return devui_fw_hello_put(&h, p, cap, used);
}

static void hook_frame(void *ctx, devui_conn_t *c, uint8_t type, const uint8_t *payload, size_t len)
{
    devui_ota_t *e = (devui_ota_t *)ctx;
    uint64_t now;
    e->conn = c;
    if (type == DEVUI_T_FW_OFFER) {
        on_offer(e, payload, len);
        pump(e, now_ms(e));
        return;
    }
    if (type != DEVUI_T_FW_CHUNK || e->phase != DEVUI_OTA_DOWNLOADING || !channel(e)) {
        logm(e, DEVUI_LOG_INFO, DEVUI_STR("ota: FW_CHUNK with no download by the channel: ignored"));
        return;
    }
    if (payload == NULL) { /* out of the window: the receiver closed it (§13m.4) */
        fail(e, DEVUI_FW_E_WINDOW, false, 0);
        pump(e, now_ms(e));
        return;
    }
    if (len < 9u || devui_get_u32(payload) != e->offer.release) {
        return; /* the receiver's window has the release of the last FW_WANT: never */
    }
    if (take(e, payload + 8, len - 8u) != 0u) {
        devui_conn_fw_close(c);
        pump(e, now_ms(e));
        return;
    }
    e->ch_next += (uint32_t)(len - 8u);
    if (devui_fw_pipe_total(&e->pipe) != 0u && e->received >= devui_fw_pipe_total(&e->pipe)) {
        devui_conn_fw_close(c); /* the end: the artifact's size comes from the header (§13m.4) */
        complete(e);
    } else if (e->ch_next - e->want_at >= window(e) / 2u) {
        e->want_owed = true; /* half the window consumed: the next, so the stream does not stop */
    }
    now = now_ms(e);
    pump(e, now);
}

static void hook_link(void *ctx, devui_conn_t *c, bool up)
{
    devui_ota_t *e = (devui_ota_t *)ctx;
    uint64_t now = now_ms(e);
    e->conn = c;
    e->link_up = up;
    if (!up) {
        e->confirm_at = 0; /* the confirmation counts on a connection that stays up */
        lock(e);
        e->qn = 0; /* what did not go does not come back: the FW_LAST of the next HELLO tells (§13m.3) */
        unlock(e);
        return;
    }
    if (e->phase == DEVUI_OTA_CONFIRMING && e->cfg.no_way_back) {
        confirm(e); /* the ESP8266: the HELLO of the new image got its HELLO_ACK, and there is nothing to go back to */
    } else if (e->phase == DEVUI_OTA_CONFIRMING && (e->acked || now - e->boot_ms < deadline_ms(e))) {
        e->acked = true; /* reconnected in time (D-OTA22): the 60 s and is_healthy go on, up to the cap */
        e->confirm_at = now + confirm_ms(e);
    }
    if (e->phase == DEVUI_OTA_DOWNLOADING && channel(e)) {
        e->want_owed = true; /* the resume, from where it stopped, with no new offer (§13m.4) */
        e->last_byte_at = now;
    }
    if (e->last_owed && e->has_last) { /* an outcome seen at the boot: aplicada, revertida or falhou (§13m.3) */
        devui_fw_status_t s;
        memset(&s, 0, sizeof s);
        s.release = devui_get_u32(e->last);
        s.state = e->last[4];
        s.error = e->last[5];
        lock(e);
        push(e, &s, true);
        unlock(e);
    }
    pump(e, now);
}

static void hook_tick(void *ctx, devui_conn_t *c, uint64_t now)
{
    devui_ota_t *e = (devui_ota_t *)ctx;
    devui_ota_phase_t phase;
    bool owed;
    e->conn = c;
    lock(e);
    phase = e->phase;
    owed = e->stage_owed;
    unlock(e);
    if (phase == DEVUI_OTA_DOWNLOADING && owed && (e->port.url_busy == NULL || !e->port.url_busy(e->port.ctx))) {
        start_stage(e); /* the next artifact of the release (1.7.0): the task of the one before has closed */
    } else if (phase == DEVUI_OTA_DOWNLOADING && channel(e) && e->link_up &&
        now - e->last_byte_at >= (e->cfg.stall_ms != 0u ? e->cfg.stall_ms : 30000u)) {
        if (e->stalls < DEVUI_OTA_STALL_DROPS) {
            /* 1.23.0: the bytes may still be on their way (a Wi-Fi losing in bursts, the Borda retransmitting with a
             * growing RTO: the CYD of 19/12/2026, three falhou 3 and the release suspended). A new connection starts
             * the TCP again, and its HELLO_ACK resumes from ch_next (§13m.4): nothing taken is lost, nothing in the
             * brake. The count of the stall starts again at the drop, and again at the reconnection (link) */
            e->stalls++;
            e->last_byte_at = now;
            logm(e, DEVUI_LOG_WARN, DEVUI_STR("ota: no firmware byte for the stall deadline: the connection is "
                                              "closed, and the download resumes on the next one"));
            devui_conn_fw_drop(c);
        } else {
            devui_conn_fw_close(c);
            fail(e, DEVUI_FW_E_TIMEOUT, false, 0); /* prazo: the drops gave nothing (§13m.3) */
        }
    } else if (phase == DEVUI_OTA_CONFIRMING && !e->cfg.no_way_back) {
        if (e->confirm_at != 0u && now >= e->confirm_at) {
            bool healthy = e->hooks.is_healthy == NULL || e->hooks.is_healthy(e->hooks.ctx);
            if (healthy) {
                confirm(e);
            } else {
                revert(e, DEVUI_FW_E_HEALTH);
            }
        } else if (now - e->boot_ms >= confirm_limit(e)) {
            revert(e, DEVUI_FW_E_HEALTH); /* no reconnection by the deadline, or no confirmation by the cap */
        }
    } else if (phase == DEVUI_OTA_PROMOTED) {
        if (!e->ready_asked && (e->qn == 0u || !e->link_up)) {
            int r = e->hooks.on_ready != NULL ? e->hooks.on_ready(e->hooks.ctx, e->offer.release) : DEVUI_OTA_RESTART_NOW;
            e->ready_asked = true;
            if (r == DEVUI_OTA_RESTART_NOW) {
                e->restart_at = now + (e->cfg.restart_delay_ms != 0u ? e->cfg.restart_delay_ms : 2000u);
            }
        }
        if (e->restart_at != 0u && now >= e->restart_at) {
            logm(e, DEVUI_LOG_INFO, DEVUI_STR("ota: restarting into the new image"));
            e->restart_at = 0;
            e->port.restart(e->port.ctx);
        }
    }
    pump(e, now);
}

/* --- the URL mode, from the port's download task ------------------------------------------------------------------ */

uint8_t devui_ota_feed(devui_ota_t *e, const uint8_t *data, size_t n)
{
    bool on;
    bool done;
    lock(e);
    on = e->phase == DEVUI_OTA_DOWNLOADING && !channel(e);
    done = e->stage_done;
    unlock(e);
    if (!on) {
        return e->pipe.error != 0u ? e->pipe.error : DEVUI_FW_E_NET;
    }
    if (done) {
        return DEVUI_FW_AX_HAVE; /* the stage already ended (an attachment already here): stop reading */
    }
    return take(e, data, n);
}

void devui_ota_url_end(devui_ota_t *e, uint8_t error, uint32_t detail)
{
    bool on;
    bool done;
    lock(e);
    on = e->phase == DEVUI_OTA_DOWNLOADING && !channel(e);
    done = e->stage_done;
    unlock(e);
    if (!on || done) {
        return; /* done: the stage ended at its header (already here), and the port closes its stream */
    }
    if (error != 0u) {
        fail(e, error, detail != 0u, detail);
        return;
    }
    if (e->stage < e->ax_n) {
        ax_complete(e);
        return;
    }
    complete(e);
}

uint8_t devui_ota_url_head(int64_t fetched, bool timed_out, int status, uint32_t *detail)
{
    if (fetched < 0 || status <= 0) {
        /* the head did not come (the connection fell, the TLS, the timeout): the network's, never an http 0 */
        *detail = fetched >= 0 ? 0u : fetched < -(int64_t)0x7FFFFFFF ? 0xFFFFFFFFu : (uint32_t)(-fetched);
        return timed_out ? DEVUI_FW_E_TIMEOUT : DEVUI_FW_E_NET;
    }
    if (status != 200) {
        *detail = (uint32_t)status; /* 403: the URL expired */
        return DEVUI_FW_E_HTTP;
    }
    *detail = 0;
    return 0;
}

int devui_ota_restart(devui_ota_t *e)
{
    if (e->phase != DEVUI_OTA_PROMOTED) {
        return DEVUI_ERR;
    }
    e->port.restart(e->port.ctx);
    return DEVUI_OK;
}

devui_ota_phase_t devui_ota_phase(const devui_ota_t *e)
{
    return e->phase;
}

void devui_ota_read_progress(devui_ota_t *e, devui_ota_progress_t *out)
{
    uint64_t rec, total;
    memset(out, 0, sizeof *out);
    lock(e);
    out->phase = e->phase;
    rec = e->received;
    total = e->total;
    if (e->phase == DEVUI_OTA_DOWNLOADING || e->phase == DEVUI_OTA_PROMOTED) {
        out->release = e->offer.release;
        if (total == 0u) {
            total = (uint64_t)DEVUI_FW_HEADER_LEN + e->offer.size; /* the header not read yet: the offer's size */
        }
    } else if (e->phase == DEVUI_OTA_CONFIRMING) {
        out->release = e->pend_release;
    }
    unlock(e);
    switch (out->phase) {
    case DEVUI_OTA_DOWNLOADING:
        out->received = rec > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)rec;
        out->total = total > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)total;
        out->percent = (uint8_t)(rec >= total ? 100u : rec * 100u / total);
        break;
    case DEVUI_OTA_PROMOTED:
        out->received = rec > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)rec;
        out->total = out->received;
        out->percent = 100u;
        break;
    case DEVUI_OTA_CONFIRMING:
        out->percent = 100u;
        break;
    default:
        break;
    }
}

int devui_ota_attachment_find(devui_ota_t *e, const char *name, uint8_t *slot, devui_fw_ax_header_t *out)
{
    const devui_ota_axrec_t *r = NULL;
    const uint8_t *sha;
    uint8_t raw[DEVUI_FW_AX_HEADER_LEN], s;
    uint32_t cap;
    size_t len = name != NULL ? strlen(name) : 0u;
    devui_ota_phase_t phase;
    if (!e->ax_on || len == 0u || len > DEVUI_FW_ATTACH_NAME_MAX || slot == NULL || out == NULL) {
        return DEVUI_ERR_NOT_FOUND;
    }
    devui_ota_axrec_t rec;
    lock(e); /* applied() rewrites the records from the SDK's task: a copy under the lock */
    phase = e->phase;
    /* the release of the image running: the one promoted while it waits for its confirmation, else the confirmed one
     * (an image flashed by cable has neither: run_matches false) */
    if (phase == DEVUI_OTA_CONFIRMING && e->pend_release != 0u && e->axpend.release == e->pend_release) {
        rec = e->axpend;
        r = &rec;
    } else if (e->run_matches && e->run_release != 0u && e->axrun.release == e->run_release) {
        rec = e->axrun;
        r = &rec;
    }
    unlock(e);
    sha = r != NULL ? ax_rec_sha(r, name, len) : NULL;
    if (sha == NULL || e->port.ax_slot == NULL) {
        return DEVUI_ERR_NOT_FOUND;
    }
    for (s = 0; s < 2u; s++) {
        if (e->port.ax_slot(e->port.ctx, name, s, &cap, raw) == 0 && devui_fw_ax_header_read(raw, out) == 0u &&
            out->name_len == len && memcmp(out->name, name, len) == 0 && memcmp(out->image_sha256, sha, 32) == 0) {
            *slot = s;
            return DEVUI_OK;
        }
    }
    return DEVUI_ERR_NOT_FOUND;
}

int devui_ota_attachment_info_of(devui_ota_t *e, const char *name, bool before, devui_ota_ax_info_t *out)
{
    const devui_ota_ax_info_t *a = NULL;
    size_t len = name != NULL ? strlen(name) : 0u;
    if (!e->ax_on || len == 0u || len > DEVUI_FW_ATTACH_NAME_MAX || out == NULL) {
        return DEVUI_ERR_NOT_FOUND;
    }
    lock(e); /* applied() rewrites the records from the SDK's task */
    if (e->phase == DEVUI_OTA_CONFIRMING && e->pend_release != 0u && e->axpend.release == e->pend_release) {
        /* the new image waits: it is the promoted one's; the one before, the release confirmed */
        if (!before) {
            a = ax_rec_find(&e->axpend, name, len);
        } else if (e->run_release != 0u && e->axrun.release == e->run_release) {
            a = ax_rec_find(&e->axrun, name, len);
        }
    } else if (e->run_matches && e->run_release != 0u && e->axrun.release == e->run_release) {
        a = before ? ax_rec_find(&e->axprev, name, len) : ax_rec_find(&e->axrun, name, len);
    }
    if (a != NULL) {
        *out = *a;
    }
    unlock(e);
    return a != NULL ? DEVUI_OK : DEVUI_ERR_NOT_FOUND;
}

const devui_conn_fw_t *devui_ota_conn_hooks(devui_ota_t *e)
{
    return &e->conn_hooks;
}

/* --- the boot ----------------------------------------------------------------------------------------------------- */

int devui_ota_init(devui_ota_t *e, const devui_hal_t *hal, const devui_ota_config_t *cfg, const devui_ota_port_t *port,
                   const devui_ota_hooks_t *hooks)
{
    const devui_ota_port_t *p = port;
    uint8_t b[40], cur[32];
    devui_ota_platform_t pl;
    bool have_cur;
    uint32_t doing = 0; /* the mark ota_em_curso: the release of an OTA the boot interrupted, 0 none */
    uint8_t i;
    memset(e, 0, sizeof *e);
    if (cfg == NULL || hal == NULL || p == NULL || cfg->keys == NULL || cfg->n_keys == 0u ||
        cfg->n_keys > DEVUI_FW_KEYS_MAX || (cfg->modes & (DEVUI_FW_CAP_URL | DEVUI_FW_CAP_CHANNEL)) == 0u ||
        hal->crypto.sha256 == NULL || hal->crypto.ed25519_verify == NULL || p->state == NULL || p->begin == NULL ||
        p->write == NULL || p->end == NULL || p->abort == NULL || p->read == NULL || p->set_boot == NULL ||
        p->mark_valid == NULL || p->revert == NULL || p->restart == NULL || p->running_id == NULL ||
        p->hash_begin == NULL || p->hash_update == NULL || p->hash_end == NULL ||
        ((cfg->modes & DEVUI_FW_CAP_URL) != 0u && p->url_start == NULL) || (p->lock == NULL) != (p->unlock == NULL)) {
        return DEVUI_ERR;
    }
    {
        /* the attachments (1.7.0): the five ax_* or none */
        int ax = (p->ax_slot != NULL) + (p->ax_begin != NULL) + (p->ax_write != NULL) + (p->ax_read_sha256 != NULL) +
                 (p->ax_commit != NULL);
        if (ax != 0 && ax != 5) {
            return DEVUI_ERR;
        }
    }
    if (hooks != NULL) {
        /* the attachments handed to the app (1.8.0): the four or none */
        int d = (hooks->ax_capacity != NULL) + (hooks->ax_begin != NULL) + (hooks->ax_write != NULL) +
                (hooks->ax_end != NULL);
        if (d != 0 && d != 4) {
            return DEVUI_ERR;
        }
    }
    e->cfg = *cfg;
    e->port = *p;
    if (hooks != NULL) {
        e->hooks = *hooks;
    }
    e->hal = *hal;
    e->ax_on = (p->ax_slot != NULL || e->hooks.ax_capacity != NULL) && p->url_busy != NULL && cfg->url_buf != NULL &&
               cfg->url_buf_len >= DEVUI_OTA_URL_BUF_MIN &&
               cfg->url_buf_len <= 0xFFFFu && (cfg->modes & DEVUI_FW_CAP_URL) != 0u;
    for (i = 0; i < cfg->n_keys; i++) {
        if (devui_fw_key_id(&e->hal.crypto, cfg->keys[i], e->key_ids[i]) != DEVUI_OK) {
            return DEVUI_ERR;
        }
    }
    e->conn_hooks.hello = hook_hello;
    e->conn_hooks.frame = hook_frame;
    e->conn_hooks.link = hook_link;
    e->conn_hooks.tick = hook_tick;
    e->conn_hooks.ctx = e;
    e->boot_ms = now_ms(e);

    if (load(e, KEY_FLOOR, b, 4)) {
        e->floor = devui_get_u32(b);
    }
    if (load(e, KEY_RUN, b, 36)) {
        e->run_release = devui_get_u32(b);
        memcpy(e->run_id, b + 4, 32);
    }
    if (load(e, KEY_LAST, b, 7) && devui_get_u32(b) != 0u) {
        e->has_last = true;
        memcpy(e->last, b, 6);
        e->last_owed = b[6] != 0u;
    }
    if (load(e, KEY_BRAKE, b, 6)) {
        e->brake_release = devui_get_u32(b);
        e->brake_fails = b[4];
        e->brake_suspended = b[5] != 0u;
    }
    if (load(e, KEY_PEND, b, 40)) {
        e->pend_release = devui_get_u32(b);
        e->pend_secver = devui_get_u32(b + 4);
        memcpy(e->pend_id, b + 8, 32);
    }
    floor_of_another_ring(e, e->pend_release != 0u);
    if (load(e, KEY_NORB, b, 1)) {
        e->no_rollback = b[0] != 0u;
    }
    if (load(e, KEY_DOING, b, 4)) {
        doing = devui_get_u32(b);
    }
    load_ax(e, KEY_AXPEND, &e->axpend);
    load_ax(e, KEY_AXRUN, &e->axrun);
    load_ax(e, KEY_AXPREV, &e->axprev);
    memset(&pl, 0, sizeof pl);
    e->port.state(e->port.ctx, &pl);
    /* the identity of the image running only when there is one to compare with: it may read the whole image (the
     * ESP8266 hashes its sketch from the flash) */
    have_cur = (e->pend_release != 0u || e->run_release != 0u) && e->port.running_id(e->port.ctx, cur);

    if (e->pend_release != 0u) {
        if (have_cur && memcmp(cur, e->pend_id, 32) == 0) {
            if (doing == e->pend_release) {
                /* the power went after the promotion and before the mark was cleared (promote): it took, and this is
                 * no interrupted OTA */
                doing = 0;
                save_doing(e, 0);
            }
            if (pl.valid && !e->cfg.no_way_back) {
                /* the new image runs and is already valid: the app confirmed it before this init, or the SDK did and
                 * the power went before fw_pend was cleared. Aplicada, told at the next connection, with no
                 * CONFIRMING: its deadline would revert by hand an image already confirmed (1.3.0) */
                applied(e, e->pend_release, true);
                logm(e, DEVUI_LOG_INFO, DEVUI_STR("ota: the new image runs already valid: aplicada"));
            } else {
                e->phase = DEVUI_OTA_CONFIRMING; /* the new image runs: it confirms itself or goes back (D-OTA5) */
            }
            if (e->phase == DEVUI_OTA_CONFIRMING && pl.new_unverified && pl.rollback && !e->no_rollback) {
                /* an OTA's image booted NEW: the bootloader did not mark it pending, so it has no rollback (T39.4) */
                e->no_rollback = true;
                b[0] = 1;
                save(e, KEY_NORB, b, 1);
                logm(e, DEVUI_LOG_WARN, DEVUI_STR("ota: this bootloader has no rollback (the new image booted NEW)"));
            }
        } else if (doing == e->pend_release) {
            /* the record was kept, and the power went before the promotion took (promote): an OTA interrupted (below),
             * not a reversion */
            e->pend_release = 0;
            save_pend(e);
        } else if (e->cfg.no_way_back) {
            /* the ESP8266: promoted, and the image promoted does not run. Either the eboot never copied (its command,
             * in the RTC's memory, went with the power before the restart) and the image before runs, or the power
             * went in the middle of the copy: the eboot does not resume it, and what runs is a mixture of the two (it
             * ran only by chance; most of them do not boot at all). Neither is the image's fault, and nothing was
             * reverted: falhou, interrompido, one failure of the brake; the release is offered again, and a whole
             * copy mends the mixture. The image before is told apart by its identity, when one was kept */
            uint32_t r = e->pend_release;
            set_last(e, r, DEVUI_FW_FAILED, DEVUI_FW_E_INTERRUPTED, true);
            brake_fail(e, r);
            e->pend_release = 0;
            save_pend(e);
            if (have_cur && e->run_release != 0u && memcmp(cur, e->run_id, 32) == 0) {
                logm(e, DEVUI_LOG_WARN,
                     DEVUI_STR("ota: the image promoted was never copied: the board runs the one before"));
            } else if (have_cur && e->run_release != 0u) {
                /* or the board was flashed by cable since the last update: then the image before is not the one
                 * kept either, and the two cannot be told apart */
                logm(e, DEVUI_LOG_WARN, DEVUI_STR("ota: the image promoted was not copied whole: the one running is "
                                                  "neither it nor the one the last update applied (a copy interrupted, "
                                                  "or a flash by cable)"));
            } else {
                logm(e, DEVUI_LOG_WARN, DEVUI_STR("ota: the image promoted does not run: never copied, or its copy "
                                                  "was interrupted"));
            }
        } else {
            /* promoted, and the image before runs: the bootloader went back before the confirmation (lesson 8) */
            uint32_t r = e->pend_release;
            set_last(e, r, DEVUI_FW_REVERTED, DEVUI_FW_E_NO_CONFIRM, true);
            brake_suspend(e, r);
            e->pend_release = 0;
            save_pend(e);
            logm(e, DEVUI_LOG_WARN, DEVUI_STR("ota: the image before runs again: the new one was reverted"));
        }
    } else if (pl.pending_verify) {
        e->phase = DEVUI_OTA_CONFIRMING; /* pending with no record (an erased storage): confirmed as any other */
    }
    if (doing != 0u) {
        uint32_t r = doing;
        set_last(e, r, DEVUI_FW_FAILED, DEVUI_FW_E_INTERRUPTED, true); /* the board restarted in the middle */
        brake_fail(e, r);
        save_doing(e, 0);
        logm(e, DEVUI_LOG_WARN, DEVUI_STR("ota: an update was interrupted by a restart (falhou, interrompido)"));
    }
    e->run_matches = e->run_release != 0u && have_cur && memcmp(cur, e->run_id, 32) == 0;
    return DEVUI_OK;
}
