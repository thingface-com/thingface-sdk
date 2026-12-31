#include "devui/devui_rx.h"

#include "devui/devui_fw.h"

#include <stdlib.h>
#include <string.h>

/* The reassembly's memory (devui_rx.h): the port's allocator when the core is built with DEVUI_PORT_ALLOC, the C
 * library's otherwise. A test may set DEVUI_REALLOC and DEVUI_FREE itself before including this file. */
#ifdef DEVUI_PORT_ALLOC
#ifndef DEVUI_REALLOC
#define DEVUI_REALLOC devui_port_realloc
#endif
#ifndef DEVUI_FREE
#define DEVUI_FREE devui_port_free
#endif
#endif
#ifndef DEVUI_REALLOC
#define DEVUI_REALLOC realloc
#endif
#ifndef DEVUI_FREE
#define DEVUI_FREE free
#endif

void devui_rx_config_default(devui_rx_config_t *cfg, devui_role_t role)
{
    cfg->role = role;
    cfg->max_rx_frame = role == DEVUI_ROLE_DEVICE ? 1024u : 4096u;
    cfg->max_rx_msg = role == DEVUI_ROLE_DEVICE ? 4096u : 65536u;
    cfg->max_sessions = 4u;
    cfg->vault = false;
    cfg->contract = false;
}

void devui_rx_init(devui_rx_t *rx, const devui_rx_config_t *cfg)
{
    memset(rx, 0, sizeof *rx);
    rx->cfg = *cfg;
    if (rx->cfg.max_sessions > DEVUI_RX_MAX_SESSIONS) {
        rx->cfg.max_sessions = DEVUI_RX_MAX_SESSIONS;
    }
    rx->phase = DEVUI_PHASE_READY;
}

#if DEVUI_RX_SECRETS
bool (*devui_rx_secret)(uint8_t flags, const uint8_t *msg, size_t len, const uint8_t *p, size_t n);

bool devui_rx_took(uint8_t flags, const uint8_t *msg, size_t len, const uint8_t *p, size_t n)
{
    return devui_rx_secret != NULL && len != 0 && devui_rx_secret(flags, msg, len, p, n);
}

void devui_rx_free(uint8_t flags, uint8_t *msg, size_t len)
{
    (void)devui_rx_took(flags, msg, len, msg, len);
    DEVUI_FREE(msg);
}

uint8_t *devui_rx_grow(uint8_t flags, uint8_t *msg, size_t len, size_t n)
{
    if (devui_rx_took(flags, msg, len, NULL, 0)) { /* a realloc may leave the old one behind, as it was */
        uint8_t *more = (uint8_t *)DEVUI_REALLOC(NULL, len + n);
        if (more != NULL) {
            memcpy(more, msg, len);
            devui_rx_free(flags, msg, len);
        }
        return more;
    }
    return (uint8_t *)DEVUI_REALLOC(msg, len + n);
}
#else
#define devui_rx_free(flags, msg, len) DEVUI_FREE(msg)
#define devui_rx_grow(flags, msg, len, n) (uint8_t *)DEVUI_REALLOC(msg, (len) + (n))
#define devui_rx_took(flags, msg, len, p, n) ((void)0)
#endif

static void slot_clear(devui_rx_slot_t *s)
{
    devui_rx_free(s->flags, s->buf, s->len);
    memset(s, 0, sizeof *s);
}

void devui_rx_drop_order(devui_rx_t *rx)
{
    DEVUI_FREE(rx->order_buf);
    rx->order_buf = NULL;
    rx->order_len = 0;
    rx->order_active = false;
}

void devui_rx_deinit(devui_rx_t *rx)
{
    size_t i;
    for (i = 0; i < DEVUI_RX_SLOTS; i++) {
        slot_clear(&rx->slots[i]);
    }
    DEVUI_FREE(rx->delivered);
    rx->delivered = NULL;
    devui_rx_drop_order(rx);
}

void devui_rx_set_phase(devui_rx_t *rx, devui_phase_t phase)
{
    rx->phase = phase;
}

static int session_index(const devui_rx_t *rx, uint16_t session)
{
    uint8_t i;
    for (i = 0; i < rx->n_sessions; i++) {
        if (rx->sessions[i] == session) {
            return (int)i;
        }
    }
    return -1;
}

bool devui_rx_session_is_open(const devui_rx_t *rx, uint16_t session)
{
    return session_index(rx, session) >= 0;
}

bool devui_rx_open_session(devui_rx_t *rx, uint16_t session)
{
    if (session == DEVUI_SESSION_CONN || session > DEVUI_SESSION_CLOUD_MAX) {
        return false;
    }
    if (devui_rx_session_is_open(rx, session) || rx->n_sessions >= rx->cfg.max_sessions) {
        return false;
    }
    rx->sessions[rx->n_sessions] = session;
    rx->in_flight[rx->n_sessions] = 0;
    rx->n_sessions++;
    return true;
}

static void drop_slots_of(devui_rx_t *rx, uint16_t session)
{
    size_t i;
    for (i = 0; i < DEVUI_RX_SLOTS; i++) {
        if (rx->slots[i].active && rx->slots[i].session == session) {
            slot_clear(&rx->slots[i]);
        }
    }
}

static void close_session(devui_rx_t *rx, uint16_t session)
{
    int i = session_index(rx, session);
    if (i < 0) {
        return;
    }
    rx->n_sessions--;
    rx->sessions[i] = rx->sessions[rx->n_sessions];
    rx->in_flight[i] = rx->in_flight[rx->n_sessions];
    drop_slots_of(rx, session);
}

void devui_rx_close_session(devui_rx_t *rx, uint16_t session)
{
    close_session(rx, session);
}

void devui_rx_note_sent(devui_rx_t *rx, uint16_t session, uint32_t bytes)
{
    int i;
    if (rx->cfg.role == DEVUI_ROLE_DEVICE) {
        rx->uplink_in_flight += bytes; /* the uplink window is the connection's (spec §8) */
        return;
    }
    i = session_index(rx, session);
    if (i >= 0) {
        rx->in_flight[i] += bytes;
    }
}

void devui_rx_set_bundle_want(devui_rx_t *rx, bool open)
{
    rx->bundle_want_open = open;
}

/* --- tables of spec §5 ------------------------------------------------------------------------------------------- */

/* Can this side receive this known type? */
static bool direction_ok(devui_role_t role, uint8_t t)
{
    switch (t) {
    case DEVUI_T_SESSION_CLOSE:
    case DEVUI_T_DATA:
    case DEVUI_T_ACK:
    case DEVUI_T_CREDIT:
    case DEVUI_T_PAIR: /* each operation has its side (pair_valid) */
    case DEVUI_T_ERROR:
    case DEVUI_T_RTC: /* §13p.2 */
    case DEVUI_T_CONTRACT: /* contrato-1.md §4 */
        return true; /* both ways */
    case DEVUI_T_HELLO:
    case DEVUI_T_BUNDLE_CHUNK:
    case DEVUI_T_UNPAIR: /* the reset (§6.4) only goes up */
    case DEVUI_T_AUDIT:  /* and so does the business event (F3, §13c) */
    case DEVUI_T_NOTIFY: /* and the notice to the phones (P96); PHONE_EVENT only comes down */
    case DEVUI_T_CALL:   /* and the call of another device (F3 B18 stage 4, §13f); CALL_REPLY only comes down */
    case DEVUI_T_DB:     /* and the request to the simple database (§13k, P82); DB_REPLY only comes down */
    case DEVUI_T_FW_STATUS: /* and the firmware update's state and request (§13m, P87); FW_OFFER and FW_CHUNK */
    case DEVUI_T_FW_WANT:   /* only come down */
    case DEVUI_T_FETCH:      /* and the request through the cloud and its credit (§13o); FETCH_REPLY and FETCH_CHUNK */
    case DEVUI_T_FETCH_WANT: /* only come down */
    case DEVUI_T_PUBLISH:    /* and the contract's message (P95); PUBLISH_ACK only comes down */
        return role == DEVUI_ROLE_CLOUD;
    default:
        /* CHALLENGE, HELLO_ACK, SESSION_OPEN, BUNDLE_WANT/DONE, PARAMS, GOAWAY, OWNER_CHANGED, TRUST_ORDER,
         * OWNER_KEY and PREFS: on the cloud, the 1.2 refuses OWNER_CHANGED and TRUST_ORDER with 4400 (§13b.1,
         * §13b.2), where the 1.1 ignored them as reserved; OWNER_KEY too (P72), and PREFS (§13l.2, P83) */
        return role == DEVUI_ROLE_DEVICE;
    }
}

/* Types whose session field must be 0. */
static bool conn_only(uint8_t t)
{
    switch (t) {
    case DEVUI_T_CHALLENGE:
    case DEVUI_T_HELLO:
    case DEVUI_T_HELLO_ACK:
    case DEVUI_T_BUNDLE_WANT:
    case DEVUI_T_BUNDLE_CHUNK:
    case DEVUI_T_BUNDLE_DONE:
    case DEVUI_T_PAIR:   /* F1 */
    case DEVUI_T_UNPAIR: /* F1 */
    case DEVUI_T_PARAMS:
    case DEVUI_T_GOAWAY:
    case DEVUI_T_OWNER_CHANGED: /* F2, 1.2 */
    case DEVUI_T_TRUST_ORDER:   /* F2, 1.2 */
    case DEVUI_T_AUDIT:         /* F3 */
    case DEVUI_T_NOTIFY:        /* the phone's resources, P96 */
    case DEVUI_T_PHONE_EVENT:
    case DEVUI_T_CALL:          /* F3 B18 stage 4 */
    case DEVUI_T_CALL_REPLY:
    case DEVUI_T_DB:            /* the simple database, P82 */
    case DEVUI_T_DB_REPLY:
    case DEVUI_T_OWNER_KEY:     /* F3, P72 */
    case DEVUI_T_PREFS:         /* the account's preferences, P83 */
    case DEVUI_T_FW_OFFER:      /* the firmware update, P87 */
    case DEVUI_T_FW_STATUS:
    case DEVUI_T_FW_WANT:
    case DEVUI_T_FW_CHUNK:
    case DEVUI_T_FETCH:         /* the requests through the cloud, §13o */
    case DEVUI_T_FETCH_REPLY:
    case DEVUI_T_FETCH_CHUNK:
    case DEVUI_T_FETCH_WANT:
    case DEVUI_T_PUBLISH:       /* the binary contract, P95 */
    case DEVUI_T_PUBLISH_ACK:
    case DEVUI_T_CONTRACT:
        return true;
    default:
        return false;
    }
}

/* The frames of the binary contract: unknown types where none is in use (devui_rx_config_t.contract). */
static bool of_contract(uint8_t t)
{
    return t == DEVUI_T_PUBLISH || t == DEVUI_T_PUBLISH_ACK || t == DEVUI_T_CONTRACT;
}

static bool is_handshake_type(uint8_t t)
{
    return t == DEVUI_T_CHALLENGE || t == DEVUI_T_HELLO || t == DEVUI_T_HELLO_ACK;
}

/* Frames that reference the other side's id instead of taking one from the sequence (§3.3). */
static bool is_reference(uint8_t t, uint8_t flags)
{
    return t == DEVUI_T_ACK || t == DEVUI_T_ERROR || t == DEVUI_T_CREDIT ||
           (t == DEVUI_T_DATA && (flags & DEVUI_F_REPLY) != 0);
}

static const uint8_t *required_tlvs(uint8_t t, size_t *n)
{
    static const uint8_t challenge[] = {DEVUI_TLV_NONCE, DEVUI_TLV_CONN_ID, DEVUI_TLV_SERVER_TIME_MS};
    static const uint8_t hello[] = {DEVUI_TLV_PUBKEY,       DEVUI_TLV_PROTO_VERSION, DEVUI_TLV_SDK_VERSION,
                                    DEVUI_TLV_CHIP,         DEVUI_TLV_MAX_RX_FRAME,  DEVUI_TLV_MAX_RX_MSG,
                                    DEVUI_TLV_SESSION_WINDOW, DEVUI_TLV_MAX_TX_MSG,  DEVUI_TLV_MAX_SESSIONS,
                                    DEVUI_TLV_SIGNATURE};
    static const uint8_t hello_ack[] = {DEVUI_TLV_OWNED};
    static const uint8_t session_open[] = {DEVUI_TLV_ROLE};
    static const uint8_t credit[] = {DEVUI_TLV_CREDIT_BYTES};
    static const uint8_t bundle_want[] = {DEVUI_TLV_OFFSET};
    static const uint8_t bundle_done[] = {DEVUI_TLV_RESULT};
    static const uint8_t goaway[] = {DEVUI_TLV_RECONNECT_WITHIN_MS};
    static const uint8_t error[] = {DEVUI_TLV_ERROR_CODE};
    static const uint8_t pair[] = {DEVUI_TLV_PAIR_OP}; /* and the TLVs of the operation (pair_valid) */
    static const uint8_t owner_changed[] = {DEVUI_TLV_OWNER_GEN};
    static const uint8_t trust_order[] = {DEVUI_TLV_ORDER_OBJECT};
    static const uint8_t audit[] = {DEVUI_TLV_AUDIT_TEXT};
    static const uint8_t phone_event[] = {DEVUI_TLV_PHONE_KIND};
    static const uint8_t call[] = {DEVUI_TLV_CALL_ALIAS};
    static const uint8_t call_reply[] = {DEVUI_TLV_CALL_ID, DEVUI_TLV_CALL_RESULT};
    static const uint8_t db[] = {DEVUI_TLV_DB_QUERY};
    static const uint8_t db_reply[] = {DEVUI_TLV_DB_ID, DEVUI_TLV_DB_RESULT};
    static const uint8_t owner_key[] = {DEVUI_TLV_OWNER_KEY_POINT, DEVUI_TLV_OWNER_KEY_SEQ, DEVUI_TLV_OWNER_SIG};
    static const uint8_t prefs[] = {DEVUI_TLV_TIME_ZONE, DEVUI_TLV_POSIX_TZ, DEVUI_TLV_LOCALE};
    static const uint8_t fw_offer[] = {DEVUI_TLV_FW_RELEASE, DEVUI_TLV_FW_MODE,
                                       DEVUI_TLV_FW_SIZE,    DEVUI_TLV_FW_SHA256,
                                       DEVUI_TLV_FW_SECURITY_VERSION, DEVUI_TLV_FW_KEY_ID,
                                       DEVUI_TLV_FW_VERSION};
    static const uint8_t fw_status[] = {DEVUI_TLV_FW_RELEASE, DEVUI_TLV_FW_STATE}; /* and the state's (fw_status_ok) */
    static const uint8_t fw_want[] = {DEVUI_TLV_FW_RELEASE, DEVUI_TLV_OFFSET, DEVUI_TLV_CREDIT_BYTES};
    static const uint8_t fetch[] = {DEVUI_TLV_FETCH_URL};
    static const uint8_t fetch_reply[] = {DEVUI_TLV_FETCH_ID, DEVUI_TLV_FETCH_RESULT};
    static const uint8_t fetch_want[] = {DEVUI_TLV_FETCH_ID, DEVUI_TLV_OFFSET, DEVUI_TLV_CREDIT_BYTES};
    static const uint8_t rtc[] = {DEVUI_TLV_RTC_OP};
    static const uint8_t publish_ack[] = {DEVUI_TLV_HISTORY_ACK};

#define REQ(arr)                          \
    do {                                  \
        *n = sizeof(arr) / sizeof(arr)[0]; \
        return arr;                       \
    } while (0)
    switch (t) {
    case DEVUI_T_CHALLENGE: REQ(challenge);
    case DEVUI_T_HELLO: REQ(hello);
    case DEVUI_T_HELLO_ACK: REQ(hello_ack);
    case DEVUI_T_SESSION_OPEN: REQ(session_open);
    case DEVUI_T_CREDIT: REQ(credit);
    case DEVUI_T_BUNDLE_WANT: REQ(bundle_want);
    case DEVUI_T_BUNDLE_DONE: REQ(bundle_done);
    case DEVUI_T_GOAWAY: REQ(goaway);
    case DEVUI_T_ERROR: REQ(error);
    case DEVUI_T_PAIR: REQ(pair);
    case DEVUI_T_OWNER_CHANGED: REQ(owner_changed);
    case DEVUI_T_TRUST_ORDER: REQ(trust_order);
    case DEVUI_T_AUDIT: REQ(audit);
    case DEVUI_T_PHONE_EVENT: REQ(phone_event);
    case DEVUI_T_CALL: REQ(call);
    case DEVUI_T_CALL_REPLY: REQ(call_reply);
    case DEVUI_T_DB: REQ(db);
    case DEVUI_T_DB_REPLY: REQ(db_reply);
    case DEVUI_T_OWNER_KEY: REQ(owner_key);
    case DEVUI_T_PREFS: REQ(prefs);
    case DEVUI_T_FW_OFFER: REQ(fw_offer);
    case DEVUI_T_FW_STATUS: REQ(fw_status);
    case DEVUI_T_FW_WANT: REQ(fw_want);
    case DEVUI_T_FETCH: REQ(fetch);
    case DEVUI_T_FETCH_REPLY: REQ(fetch_reply);
    case DEVUI_T_FETCH_WANT: REQ(fetch_want);
    case DEVUI_T_RTC: REQ(rtc);
    case DEVUI_T_PUBLISH_ACK: REQ(publish_ack);
    default:
        *n = 0;
        return NULL;
    }
#undef REQ
}

/* Checks the TLV payload of a control frame (§4, §5): structure, size of the known TLVs allowed in this frame,
 * duplicates among them, and the required ones. Returns true when valid. contract: devui_rx_config_t.contract. */
static bool tlvs_valid(uint8_t t, const uint8_t *payload, size_t len, bool contract)
{
    uint8_t seen[32];
    devui_tlv_iter_t it;
    devui_tlv_t tlv;
    devui_tlv_status_t st;
    const uint8_t *req;
    size_t n_req, i;

    memset(seen, 0, sizeof seen);
    devui_tlv_iter_init(&it, payload, len);
    while ((st = devui_tlv_next(&it, &tlv)) == DEVUI_TLV_OK) {
        if (!devui_tlv_allowed(t, tlv.type) || (tlv.type == DEVUI_TLV_PUBLISH_QUOTA && !contract)) {
            continue; /* unknown, or known but not for this frame: ignored */
        }
        if (!devui_tlv_size_ok(t, tlv.type, tlv.len)) {
            return false;
        }
        if (seen[tlv.type >> 3] & (uint8_t)(1u << (tlv.type & 7u))) {
            return false; /* known TLV repeated */
        }
        seen[tlv.type >> 3] |= (uint8_t)(1u << (tlv.type & 7u));
    }
    if (st == DEVUI_TLV_TRUNCATED) {
        return false;
    }
    req = required_tlvs(t, &n_req);
    for (i = 0; i < n_req; i++) {
        if (!(seen[req[i] >> 3] & (uint8_t)(1u << (req[i] & 7u)))) {
            return false;
        }
    }
    if (t == DEVUI_T_HELLO) {
        /* SIGNATURE must be the last TLV (§6.2): walk again and check nothing follows it. */
        devui_tlv_iter_init(&it, payload, len);
        while (devui_tlv_next(&it, &tlv) == DEVUI_TLV_OK) {
            if (tlv.type == DEVUI_TLV_SIGNATURE && it.left != 0) {
                return false;
            }
        }
    }
    return true;
}

static bool find_tlv(const uint8_t *payload, size_t len, uint8_t type, devui_tlv_t *out)
{
    devui_tlv_iter_t it;
    devui_tlv_iter_init(&it, payload, len);
    while (devui_tlv_next(&it, out) == DEVUI_TLV_OK) {
        if (out->type == type) {
            return true;
        }
    }
    return false;
}

/* A PAIR whose TLVs already passed tlvs_valid: 1 when the operation comes from the other side and carries its TLVs
 * (§6.4), 0 when not (4400), and -1 for an operation this version does not know, which is ignored and logged, as an
 * unknown type (P7; decision of 14/10). */
static int pair_check(bool cloud, const uint8_t *payload, size_t len)
{
    devui_tlv_t t;
    bool from_device;
    uint8_t need1, need2 = 0;
    uint8_t op = find_tlv(payload, len, DEVUI_TLV_PAIR_OP, &t) ? t.value[0] : 0u; /* tlvs_valid requires it */

    switch (op) {
    case DEVUI_PAIR_OP_CODE:
        from_device = true;
        need1 = DEVUI_TLV_PAIR_CODE;
        need2 = DEVUI_TLV_PAIR_TTL_S;
        break;
    case DEVUI_PAIR_OP_BUTTON:
        from_device = false;
        need1 = DEVUI_TLV_PAIR_TTL_S;
        break;
    case DEVUI_PAIR_OP_CONFIRM:
        from_device = true;
        need1 = DEVUI_TLV_PAIR_PRESSES;
        break;
    case DEVUI_PAIR_OP_RESULT:
        from_device = false;
        need1 = DEVUI_TLV_PAIR_RESULT;
        break;
    case DEVUI_PAIR_OP_CODE_ACK: /* F2, P63 */
        from_device = false;
        need1 = DEVUI_TLV_PAIR_CODE;
        break;
    default:
        return -1; /* an operation this version does not know */
    }
    return from_device == cloud && find_tlv(payload, len, need1, &t) &&
                   (need2 == 0 || find_tlv(payload, len, need2, &t))
               ? 1
               : 0;
}

/* A SESSION_OPEN of a kind the device does not serve: the tunnel (1, reserved: D24) or a kind this version does not
 * know. The device serves browser sessions (SESSION_KIND 0, the default when absent), since F3 B18 (decision A4 of
 * 26/10) API sessions (2) and, since its stage 4 (decision D2 of 27/10), another device's (3); it refuses the others at
 * once (§7.1, P45; widened to every unknown kind on 14/10: a new kind of session asks for a new version). */
static bool kind_refused(const uint8_t *payload, size_t len, bool vault)
{
    devui_tlv_t t;
    if (!find_tlv(payload, len, DEVUI_TLV_SESSION_KIND, &t)) {
        return false;
    }
    /* u8: tlvs_valid checked it. In the vault mode only browsers (P79 §3.1, decision 12) */
    return t.value[0] != DEVUI_SESSION_KIND_BROWSER &&
           (vault || (t.value[0] != DEVUI_SESSION_KIND_API && t.value[0] != DEVUI_SESSION_KIND_DEVICE));
}

/* --- reassembly (§7.3) -------------------------------------------------------------------------------------------- */

static devui_rx_slot_t *slot_find(devui_rx_t *rx, uint16_t session, uint8_t reply)
{
    size_t i;
    for (i = 0; i < DEVUI_RX_SLOTS; i++) {
        if (rx->slots[i].active && rx->slots[i].session == session && rx->slots[i].reply == reply) {
            return &rx->slots[i];
        }
    }
    return NULL;
}

static devui_rx_slot_t *slot_new(devui_rx_t *rx)
{
    size_t i;
    for (i = 0; i < DEVUI_RX_SLOTS; i++) {
        if (!rx->slots[i].active) {
            return &rx->slots[i];
        }
    }
    return NULL;
}

static bool slot_append(devui_rx_slot_t *s, const uint8_t *p, size_t n)
{
    uint8_t *nb;
    if (n == 0) {
        return true;
    }
    nb = devui_rx_grow(s->flags, s->buf, s->len, n);
    if (nb == NULL) {
        return false;
    }
    memcpy(nb + s->len, p, n);
    s->buf = nb;
    s->len += n;
    (void)devui_rx_took(s->flags, nb, s->len, p, n);
    return true;
}

static void set_out(devui_rx_out_t *out, devui_rx_kind_t kind, uint16_t code)
{
    out->kind = kind;
    out->code = code;
}

/* Refuses a message: its partial is dropped, and the slot of its key stays as a dead mark (no buffer) until another id
 * takes the key, so each piece still to come of it is refused with 4400 (§7.3, P43). A reply takes no place in the id
 * sequence, and without the mark the rest of it would come out as a whole reply. The keys never outnumber the slots
 * (DEVUI_RX_SLOTS), so the mark always finds one. */
static void refuse(devui_rx_t *rx, devui_rx_slot_t *s, const devui_hdr_t *h, uint8_t reply, uint8_t flags,
                   devui_rx_out_t *out, uint16_t code)
{
    if (s == NULL) {
        s = slot_new(rx); /* refused at its first piece: no slot yet */
    }
    if (s != NULL) {
        slot_clear(s);
        s->active = true;
        s->dead = true;
        s->session = h->session;
        s->reply = reply;
        s->flags = flags;
        s->id = h->id; /* dead for this id only */
    }
    set_out(out, DEVUI_RX_ERROR, code);
}

static void handle_data(devui_rx_t *rx, const devui_hdr_t *h, const uint8_t *payload, size_t plen,
                        devui_rx_out_t *out)
{
    uint8_t reply = (uint8_t)((h->flags & DEVUI_F_REPLY) != 0);
    uint8_t flags = (uint8_t)(h->flags & DEVUI_F_DEFINED & ~DEVUI_F_MORE);
    bool more = (h->flags & DEVUI_F_MORE) != 0;
    devui_rx_slot_t *s = slot_find(rx, h->session, reply);

    out->hdr.flags = flags;
    if (s != NULL && s->id != h->id) {
        slot_clear(s); /* another message in the middle of this one: it replaces the abandoned one (P31) */
        s = NULL;
    }
    if (s != NULL && (s->dead || s->flags != flags)) {
        refuse(rx, s, h, reply, flags, out, DEVUI_CODE_BAD_FRAME); /* the rest of a refused message, or other flags */
        return;
    }
    if ((s != NULL ? s->len : 0u) + plen > rx->cfg.max_rx_msg) {
        refuse(rx, s, h, reply, flags, out, DEVUI_CODE_TOO_LARGE);
        return;
    }
    if (s == NULL && !more) {
        out->data = payload; /* whole message in one frame: no copy */
        out->len = plen;
        set_out(out, DEVUI_RX_DELIVER, 0);
        return;
    }
    if (s == NULL) {
        s = slot_new(rx);
        if (s == NULL) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_TOO_LARGE);
            return;
        }
        s->active = true;
        s->session = h->session;
        s->reply = reply;
        s->flags = flags;
        s->id = h->id;
    }
    if (!slot_append(s, payload, plen)) {
        /* No memory for it: refused as one too large (4413). A request of a schema that comes whole is answered `busy`
         * in the same lack (devui_conn_thing.c), and this one is not: the kind of the message is only in the first piece,
         * which may be the very one that did not fit, the pieces still to come go on being refused with 4400, and the
         * test for it would be in the firmware of who has no schema. For who asks, the two say the same: it did not
         * run, and to ask again is good. A board only gets there with the message cut by who sends it. */
        refuse(rx, s, h, reply, flags, out, DEVUI_CODE_TOO_LARGE);
        return;
    }
    if (more) {
        set_out(out, DEVUI_RX_PENDING, 0);
        return;
    }
    rx->delivered = s->buf; /* hand the buffer out; freed on the next feed */
    out->data = s->buf;
    out->len = s->len;
    s->buf = NULL;
    s->len = 0;
    slot_clear(s);
    set_out(out, DEVUI_RX_DELIVER, 0);
}

/* --- TRUST_ORDER (§13b.2, P55), CALL and CALL_REPLY (§13f.1, P73) ----------------------------------------------- */

/* The control frames that come in pieces with MORE, in a row. */
static bool in_row(uint8_t t)
{
    return t == DEVUI_T_TRUST_ORDER || t == DEVUI_T_CALL || t == DEVUI_T_CALL_REPLY || t == DEVUI_T_DB ||
           t == DEVUI_T_DB_REPLY || t == DEVUI_T_FW_OFFER || t == DEVUI_T_FETCH || t == DEVUI_T_FETCH_REPLY ||
           t == DEVUI_T_RTC;
}

/* The ceiling of the reassembled payload of one of them (§13b.2, §13f.1). */
static size_t in_row_cap(const devui_rx_t *rx, uint8_t t)
{
    if (t == DEVUI_T_CALL) {
        return DEVUI_CALL_PAYLOAD_MAX;
    }
    if (t == DEVUI_T_DB) {
        return DEVUI_DB_PAYLOAD_MAX;
    }
    if (t == DEVUI_T_FETCH) {
        return DEVUI_FETCH_PAYLOAD_MAX;
    }
    if (t == DEVUI_T_RTC) {
        return DEVUI_RTC_PAYLOAD_MAX;
    }
    if (t == DEVUI_T_CALL_REPLY || t == DEVUI_T_DB_REPLY || t == DEVUI_T_FETCH_REPLY) {
        return (size_t)rx->cfg.max_rx_msg + DEVUI_CALL_REPLY_EXTRA;
    }
    if (t == DEVUI_T_FW_OFFER) {
        return rx->cfg.max_rx_msg; /* §13m.2 */
    }
    return rx->cfg.max_rx_msg < DEVUI_TRUST_ORDER_MAX ? rx->cfg.max_rx_msg : DEVUI_TRUST_ORDER_MAX;
}

/* --- the firmware update (§13m, P87) ----------------------------------------------------------------------------- */

static uint32_t tlv_u32_or0(const uint8_t *payload, size_t len, uint8_t type)
{
    devui_tlv_t v;
    return find_tlv(payload, len, type, &v) ? devui_get_u32(v.value) : 0u;
}

/* The FETCH_HEADERS (§13o.2): n (1 to 4), then each header's name (1 to 64 B of letters, digits and '-') and value (0
 * to 512 B of 0x20 to 0x7E and the tab), taking the whole TLV. A CR or LF in a value is the header injection: refused. */
bool devui_fetch_headers_ok(const uint8_t *v, size_t len)
{
    size_t i = 1, k, j;
    if (len == 0u || v[0] < 1u || v[0] > DEVUI_FETCH_HEADERS_N) {
        return false;
    }
    for (k = 0; k < v[0]; k++) {
        size_t nl_, vl;
        if (i >= len) {
            return false;
        }
        nl_ = v[i];
        if (nl_ < 1u || nl_ > DEVUI_FETCH_HEADER_NAME_MAX || i + 1u + nl_ > len) {
            return false;
        }
        for (j = 0; j < nl_; j++) {
            uint8_t ch = v[i + 1u + j];
            if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-')) {
                return false;
            }
        }
        i += 1u + nl_;
        if (i + 2u > len) {
            return false;
        }
        vl = devui_get_u16(v + i);
        if (vl > DEVUI_FETCH_HEADER_VALUE_MAX || i + 2u + vl > len) {
            return false;
        }
        for (j = 0; j < vl; j++) {
            uint8_t ch = v[i + 2u + j];
            if (!(ch == 0x09u || (ch >= 0x20u && ch <= 0x7Eu))) {
                return false;
            }
        }
        i += 2u + vl;
    }
    return i == len;
}

/* The type's rules of a reassembled FETCH (§13o.2, step 10): the URL starts with https://; the method is 1 or 2
 * (absent, GET); a body only in a POST; the headers in their form; a FETCH_MAX never 0. The product's list is the
 * cloud's (proibido), never the wire's. */
static bool fetch_ok(const uint8_t *payload, size_t len)
{
    devui_tlv_t v;
    uint8_t method = DEVUI_FETCH_METHOD_GET;
    size_t i;
    if (!find_tlv(payload, len, DEVUI_TLV_FETCH_URL, &v) || v.len < 8u || memcmp(v.value, "https://", 8) != 0) {
        return false;
    }
    for (i = 0; i < v.len; i++) { /* only visible ASCII, 0x21 to 0x7E */
        if (v.value[i] < 0x21u || v.value[i] > 0x7Eu) {
            return false;
        }
    }
    if (find_tlv(payload, len, DEVUI_TLV_FETCH_METHOD, &v)) {
        method = v.value[0];
    }
    if (method != DEVUI_FETCH_METHOD_GET && method != DEVUI_FETCH_METHOD_POST) {
        return false;
    }
    if (find_tlv(payload, len, DEVUI_TLV_FETCH_BODY, &v) && method != DEVUI_FETCH_METHOD_POST) {
        return false;
    }
    if (find_tlv(payload, len, DEVUI_TLV_FETCH_HEADERS, &v) && !devui_fetch_headers_ok(v.value, v.len)) {
        return false;
    }
    return !(find_tlv(payload, len, DEVUI_TLV_FETCH_MAX, &v) && devui_get_u32(v.value) == 0u);
}

/* The rules of the FW_OFFER (§13m.2, step 10, in this order), after tlvs_valid (its seven are there, each by its size,
 * the FW_KEY_ID of 8 B and the FW_URL of 9 B or more): FW_RELEASE and FW_SIZE not 0, FW_VERSION not empty; an FW_URL
 * that begins with https://; FW_MODE 1 with an FW_URL and 2 without; an FW_ATTACH in its form (devui_fw_attach_read)
 * and never in the mode 2 (SDK 1.7.0). Another FW_MODE is no wire defect: the device refuses the offer (reason 3). */
static bool fw_offer_ok(const uint8_t *payload, size_t len)
{
    static const char https[] = "https://";
    devui_tlv_t v, url;
    bool has_url = find_tlv(payload, len, DEVUI_TLV_FW_URL, &url);
    uint8_t mode;
    if (tlv_u32_or0(payload, len, DEVUI_TLV_FW_RELEASE) == 0u || tlv_u32_or0(payload, len, DEVUI_TLV_FW_SIZE) == 0u ||
        !find_tlv(payload, len, DEVUI_TLV_FW_VERSION, &v) || v.len == 0u) {
        return false;
    }
    if (has_url && memcmp(url.value, https, sizeof https - 1u) != 0) {
        return false;
    }
    mode = find_tlv(payload, len, DEVUI_TLV_FW_MODE, &v) ? v.value[0] : 0u;
    if ((mode == 1u && !has_url) || (mode == 2u && has_url)) {
        return false;
    }
    /* 5. the attachments (SDK 1.7.0): in their form, and never in the mode 2 */
    if (find_tlv(payload, len, DEVUI_TLV_FW_ATTACH, &v)) {
        uint8_t n;
        return mode != 2u && devui_fw_attach_read(v.value, v.len, NULL, &n);
    }
    return true;
}

/* The rules of the FW_STATUS (§13m.3): FW_RELEASE not 0, the state's TLV with it (FW_REASON with 2, FW_PROGRESS with 3,
 * FW_ERROR with 7), and an FW_PROGRESS up to 100 whatever the state. A state this version does not know asks for
 * nothing, and a TLV of another state passes. */
static bool fw_status_ok(const uint8_t *payload, size_t len)
{
    devui_tlv_t v;
    uint8_t need = 0;
    if (tlv_u32_or0(payload, len, DEVUI_TLV_FW_RELEASE) == 0u || !find_tlv(payload, len, DEVUI_TLV_FW_STATE, &v)) {
        return false;
    }
    switch (v.value[0]) {
    case 2u:
        need = DEVUI_TLV_FW_REASON;
        break;
    case 3u:
        need = DEVUI_TLV_FW_PROGRESS;
        break;
    case 7u:
        need = DEVUI_TLV_FW_ERROR;
        break;
    default:
        break;
    }
    if (need != 0u && !find_tlv(payload, len, need, &v)) {
        return false;
    }
    return !(find_tlv(payload, len, DEVUI_TLV_FW_PROGRESS, &v) && v.value[0] > 100u);
}

void devui_rx_fw_want(devui_rx_t *rx, uint32_t release, uint32_t offset, uint32_t credit)
{
    rx->fw_want_sent = true;
    rx->fw_open = true;
    rx->fw_release = release;
    rx->fw_next = offset;
    rx->fw_end = (uint64_t)offset + credit;
}

void devui_rx_fw_close(devui_rx_t *rx)
{
    rx->fw_open = false;
}

bool devui_rx_fw_take_broken(devui_rx_t *rx)
{
    bool b = rx->fw_broken;
    rx->fw_broken = false;
    return b;
}

/* The window's rule on the board's receiver (§13m.4, step 10, in this order): a payload under 9 B, or no FW_WANT sent
 * on this connection, 4400; another release, or the window closed, ignored (a piece that crossed on the way with the
 * end of the stream or a new offer); an offset other than the next byte expected, or bytes past the window's end, 4400,
 * which closes the window (fw_broken: the caller ends the download with the error 15, janela); else accepted, and the
 * next byte expected moves. */
static void fw_chunk(devui_rx_t *rx, const uint8_t *payload, size_t plen, devui_rx_out_t *out)
{
    uint32_t off;
    size_t n;
    if (plen < 9u || !rx->fw_want_sent) {
        set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
        return;
    }
    if (devui_get_u32(payload) != rx->fw_release || !rx->fw_open) {
        set_out(out, DEVUI_RX_IGNORE, 0);
        return;
    }
    off = devui_get_u32(payload + 4);
    n = plen - 8u;
    if (off != rx->fw_next || (uint64_t)off + n > rx->fw_end) {
        rx->fw_open = false;
        rx->fw_broken = true;
        set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
        return;
    }
    rx->fw_next = (uint32_t)((uint64_t)off + n);
    out->hdr.flags = 0; /* the flags are ignored: a FW_CHUNK never has MORE */
    set_out(out, DEVUI_RX_CONTROL, 0);
}

/* The rules of each type on the whole payload, after tlvs_valid (§3.4 step 10): the alias of a CALL, the CALL_ID of a
 * CALL_REPLY (§13f.1). */
static bool in_row_rules(uint8_t t, const uint8_t *payload, size_t len)
{
    devui_tlv_t v;
    if (t == DEVUI_T_CALL) {
        return find_tlv(payload, len, DEVUI_TLV_CALL_ALIAS, &v) && devui_call_alias_ok(v.value, v.len);
    }
    if (t == DEVUI_T_CALL_REPLY) {
        return find_tlv(payload, len, DEVUI_TLV_CALL_ID, &v) && devui_get_u32(v.value) != 0u;
    }
    if (t == DEVUI_T_DB) { /* the wire never checks the JSON (§13k.1): only a DB_QUERY that is not empty */
        return find_tlv(payload, len, DEVUI_TLV_DB_QUERY, &v) && v.len != 0u;
    }
    if (t == DEVUI_T_DB_REPLY) {
        return find_tlv(payload, len, DEVUI_TLV_DB_ID, &v) && devui_get_u32(v.value) != 0u;
    }
    if (t == DEVUI_T_FW_OFFER) {
        return fw_offer_ok(payload, len);
    }
    if (t == DEVUI_T_FETCH) {
        return fetch_ok(payload, len);
    }
    if (t == DEVUI_T_FETCH_REPLY) {
        return find_tlv(payload, len, DEVUI_TLV_FETCH_ID, &v) && devui_get_u32(v.value) != 0u;
    }
    return true;
}

/* A piece of a TRUST_ORDER, a CALL or a CALL_REPLY, after the steps 1 to 8: the reassembled payload up to its ceiling
 * (in_row_cap; 4413 at the piece that passes it), only MORE read from the flags, the TLVs checked in the whole (a
 * piece cuts them, §3.4), and, for the TRUST_ORDER, one order per connection to the handler. devui_rx_feed already
 * dropped a partial of another type or id, and drops this one when the piece is not kept. */
static void order_piece(devui_rx_t *rx, const devui_hdr_t *h, const uint8_t *payload, size_t plen,
                        devui_rx_out_t *out)
{
    size_t cap = in_row_cap(rx, h->type);
    bool more = (h->flags & DEVUI_F_MORE) != 0;
    const uint8_t *whole = payload;
    size_t n = plen;

    out->hdr.flags = 0;
    if (rx->order_len + plen > cap) {
        set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_TOO_LARGE);
        return;
    }
    if (rx->order_active || more) {
        if (plen != 0) {
            uint8_t *nb = (uint8_t *)DEVUI_REALLOC(rx->order_buf, rx->order_len + plen);
            if (nb == NULL) {
                set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_TOO_LARGE); /* no memory for it: refused as one too large */
                return;
            }
            memcpy(nb + rx->order_len, payload, plen);
            rx->order_buf = nb;
            rx->order_len += plen;
        }
        rx->order_active = true;
        rx->order_type = h->type;
        rx->order_id = h->id;
        if (more) {
            set_out(out, DEVUI_RX_PENDING, 0);
            return;
        }
        whole = rx->order_buf;
        n = rx->order_len;
        rx->delivered = rx->order_buf; /* handed out (also when refused below); freed on the next feed */
        rx->order_buf = NULL;
        rx->order_len = 0;
        rx->order_active = false;
    }
    if (!tlvs_valid(h->type, whole, n, rx->cfg.contract) || !in_row_rules(h->type, whole, n)) {
        set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME); /* a wire defect: it does not count as the one (§13b.2) */
        return;
    }
    out->data = whole;
    out->len = n;
    if (h->type != DEVUI_T_TRUST_ORDER) {
        set_out(out, DEVUI_RX_CONTROL, 0);
        return;
    }
    if (rx->order_delivered) {
        set_out(out, DEVUI_RX_IGNORE, 0); /* reassembled and ignored: one P-256 check per connection (DP27 (4)) */
        return;
    }
    rx->order_delivered = true;
    set_out(out, DEVUI_RX_CONTROL, 0);
}

/* --- feed (§3.4) -------------------------------------------------------------------------------------------------- */

static void feed_frame(devui_rx_t *rx, const uint8_t *buf, size_t len, devui_rx_out_t *out);

void devui_rx_feed(devui_rx_t *rx, const uint8_t *buf, size_t len, devui_rx_out_t *out)
{
    /* the pieces of a TRUST_ORDER, a CALL or a CALL_REPLY come in a row (§13b.2, §13f.1): any message that is not its
     * next piece (the same type and id) drops the partial, without an ERROR, and is handled as usual; a piece that is
     * refused drops it too */
    if (rx->order_active &&
        !(len >= DEVUI_HDR_SIZE && buf[0] == rx->order_type && devui_get_u32(buf + 4) == rx->order_id)) {
        devui_rx_drop_order(rx);
    }
    feed_frame(rx, buf, len, out);
    if (rx->order_active && !(out->kind == DEVUI_RX_PENDING && out->hdr.type == rx->order_type)) {
        devui_rx_drop_order(rx);
    }
}

static void feed_frame(devui_rx_t *rx, const uint8_t *buf, size_t len, devui_rx_out_t *out)
{
    devui_hdr_t h;
    devui_tlv_t tlv0;
    const uint8_t *payload;
    size_t plen;
    bool cloud = rx->cfg.role == DEVUI_ROLE_CLOUD;

    DEVUI_FREE(rx->delivered);
    rx->delivered = NULL;
    memset(out, 0, sizeof *out);

    /* 1. at least a header */
    if (!devui_hdr_decode(buf, len, &h)) {
        set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
        return;
    }
    out->hdr = h;
    payload = buf + DEVUI_HDR_SIZE;
    plen = len - DEVUI_HDR_SIZE;

    /* 2. frame size */
    if (len > rx->cfg.max_rx_frame) {
        set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_TOO_LARGE);
        return;
    }

    /* 3. unknown or reserved type */
    if (of_contract(h.type) && !rx->cfg.contract) {
        set_out(out, DEVUI_RX_IGNORE, 0);
        return;
    }
    if (!devui_type_is_known(h.type)) {
        set_out(out, DEVUI_RX_IGNORE, 0); /* P7 */
        return;
    }

    /* 4. phase */
    if (rx->phase == DEVUI_PHASE_HANDSHAKE) {
        bool ok = h.type == DEVUI_T_ERROR ||
                  (cloud ? h.type == DEVUI_T_HELLO : (h.type == DEVUI_T_CHALLENGE || h.type == DEVUI_T_HELLO_ACK));
        if (!ok) {
            set_out(out, DEVUI_RX_CLOSE, DEVUI_CODE_BAD_FRAME);
            return;
        }
    } else if (is_handshake_type(h.type) && direction_ok(rx->cfg.role, h.type)) {
        set_out(out, DEVUI_RX_CLOSE, DEVUI_CODE_BAD_FRAME);
        return;
    }

    /* 5. direction */
    if (!direction_ok(rx->cfg.role, h.type)) {
        set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
        return;
    }

    /* 6. session */
    if (conn_only(h.type)) {
        if (h.session != DEVUI_SESSION_CONN) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
            return;
        }
    } else if (h.type != DEVUI_T_ERROR) {
        bool zero_ok = (h.type == DEVUI_T_DATA && cloud && (h.flags & DEVUI_F_REPLY) == 0) ||
                       (h.type == DEVUI_T_CREDIT && !cloud) ||
                       (h.type == DEVUI_T_RTC && !cloud); /* the cloud's CLOSE of a channel (§13p.2) */
        if (h.session == DEVUI_SESSION_INVALID) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
            return;
        }
        if (h.session >= DEVUI_SESSION_LOCAL_MIN) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_UNKNOWN_SESSION);
            return;
        }
        if (h.session == DEVUI_SESSION_CONN) {
            if (!zero_ok) {
                set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
                return;
            }
        } else if (h.type == DEVUI_T_CREDIT && !cloud) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME); /* the uplink window is per connection */
            return;
        } else if (h.type != DEVUI_T_SESSION_OPEN && !devui_rx_session_is_open(rx, h.session)) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_UNKNOWN_SESSION);
            return;
        }
    } else if (h.session == DEVUI_SESSION_INVALID) {
        set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
        return;
    }

    /* 7. id sequence of origin frames */
    if (!is_reference(h.type, h.flags)) {
        /* A piece of a message in progress on this session repeats its id, even after other messages (§7.3). */
        bool continues = false;
        if (h.type == DEVUI_T_DATA) {
            devui_rx_slot_t *s = slot_find(rx, h.session, 0);
            continues = s != NULL && s->id == h.id;
        } else if (in_row(h.type)) {
            continues = rx->order_active && rx->order_type == h.type && rx->order_id == h.id; /* its next piece */
        }
        if (!continues) {
            if (h.id <= rx->last_id) {
                set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
                return;
            }
            rx->last_id = h.id;
        }
    }

    /* 8. flags (DATA only). E2E is in neither set, and REQUEST and REPLY never share one, so the per-direction
     * set alone rejects them too. With VAULT (P79, §3.1), E2E is in both, but never with TEXT or STATE (they go inside
     * the envelope) nor on session 0 (each tab has its own keys). */
    if (h.type == DEVUI_T_DATA) {
        uint8_t allowed = cloud ? (uint8_t)(DEVUI_F_MORE | DEVUI_F_TEXT | DEVUI_F_STATE | DEVUI_F_REPLY)
                                : (uint8_t)(DEVUI_F_MORE | DEVUI_F_TEXT | DEVUI_F_ACK_REQ | DEVUI_F_REQUEST);
        uint8_t f = (uint8_t)(h.flags & DEVUI_F_DEFINED);
        if (rx->cfg.vault) {
            allowed = (uint8_t)(allowed | DEVUI_F_E2E);
        }
        if ((f & (uint8_t)~allowed) != 0 ||
            ((f & DEVUI_F_E2E) != 0 &&
             ((f & (DEVUI_F_TEXT | DEVUI_F_STATE)) != 0 || h.session == DEVUI_SESSION_CONN))) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
            return;
        }
    }

    /* 9. TLVs of control frames; the TRUST_ORDER's, the CALL's and the CALL_REPLY's only once reassembled (a piece
     * cuts TLVs, §3.4) */
    if (in_row(h.type)) {
        order_piece(rx, &h, payload, plen, out);
        return;
    }
    if (h.type != DEVUI_T_DATA && h.type != DEVUI_T_BUNDLE_CHUNK && h.type != DEVUI_T_FW_CHUNK &&
        h.type != DEVUI_T_FETCH_CHUNK && h.type != DEVUI_T_PUBLISH &&
        !tlvs_valid(h.type, payload, plen, rx->cfg.contract)) {
        set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
        return;
    }

    /* 10. rules of each type */
    out->data = payload;
    out->len = plen;
    switch (h.type) {
    case DEVUI_T_DATA:
        handle_data(rx, &h, payload, plen, out);
        return;
    case DEVUI_T_SESSION_OPEN:
        if (devui_rx_session_is_open(rx, h.session)) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
        } else if (kind_refused(payload, plen, rx->cfg.vault)) {
            out->emit_type = DEVUI_T_SESSION_CLOSE; /* never opened: REASON 4400 (proposal: the spec names none) */
            out->data = NULL;
            out->len = 0;
            set_out(out, DEVUI_RX_EMIT, DEVUI_CODE_BAD_FRAME);
        } else if (!devui_rx_open_session(rx, h.session)) {
            out->emit_type = DEVUI_T_SESSION_CLOSE;
            out->data = NULL;
            out->len = 0;
            set_out(out, DEVUI_RX_EMIT, DEVUI_CODE_QUOTA);
        } else {
            set_out(out, DEVUI_RX_CONTROL, 0);
        }
        return;
    case DEVUI_T_SESSION_CLOSE:
        close_session(rx, h.session);
        set_out(out, DEVUI_RX_CONTROL, 0);
        return;
    case DEVUI_T_CREDIT: {
        /* a CREDIT above what is in flight is a protocol error, never a window that grows by itself (spec §8): on
         * the cloud, per session; on the device, the connection's uplink (F1 T2.3) */
        devui_tlv_t t;
        uint32_t bytes = 0;
        uint32_t *in_flight = &rx->uplink_in_flight;
        if (cloud) {
            int i = session_index(rx, h.session);
            in_flight = i < 0 ? NULL : &rx->in_flight[i];
        }
        if (find_tlv(payload, plen, DEVUI_TLV_CREDIT_BYTES, &t)) {
            bytes = devui_get_u32(t.value);
        }
        if (in_flight == NULL || bytes > *in_flight) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
            return;
        }
        *in_flight -= bytes;
        set_out(out, DEVUI_RX_CONTROL, 0);
        return;
    }
    case DEVUI_T_BUNDLE_CHUNK:
        if (!rx->bundle_want_open) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
            return;
        }
        set_out(out, DEVUI_RX_CONTROL, 0);
        return;
    case DEVUI_T_HELLO_ACK:
        devui_rx_set_phase(rx, DEVUI_PHASE_READY);
        set_out(out, DEVUI_RX_CONTROL, 0);
        return;
    case DEVUI_T_HELLO:
        /* the OTA's TLVs (§13m.1): an FW_RELEASE is never 0 (their sizes are tlvs_valid's) */
        if (find_tlv(payload, plen, DEVUI_TLV_FW_RELEASE, &tlv0) && devui_get_u32(tlv0.value) == 0u) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
            return;
        }
        set_out(out, DEVUI_RX_CONTROL, 0);
        return;
    case DEVUI_T_FW_STATUS:
        if (!fw_status_ok(payload, plen)) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
            return;
        }
        set_out(out, DEVUI_RX_CONTROL, 0);
        return;
    case DEVUI_T_FW_WANT:
        if (tlv_u32_or0(payload, plen, DEVUI_TLV_FW_RELEASE) == 0u) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
            return;
        }
        set_out(out, DEVUI_RX_CONTROL, 0);
        return;
    case DEVUI_T_FW_CHUNK:
        fw_chunk(rx, payload, plen, out);
        return;
    case DEVUI_T_FETCH_WANT:
        if (tlv_u32_or0(payload, plen, DEVUI_TLV_FETCH_ID) == 0u) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
            return;
        }
        set_out(out, DEVUI_RX_CONTROL, 0);
        return;
    case DEVUI_T_FETCH_CHUNK:
        /* the form (§13o.4): the id, the offset and at least 1 B; the body's window is the module's, which ignores what
         * is not the next byte (no 4400 for it) */
        if (plen < DEVUI_FETCH_CHUNK_MIN) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
            return;
        }
        out->hdr.flags = 0;
        set_out(out, DEVUI_RX_CONTROL, 0);
        return;
    case DEVUI_T_PUBLISH: /* the marks alone say what follows them; the cloud's module reads the rest */
        if (plen == 0u || (payload[0] & 0xF0u) != 0xD0u) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
            return;
        }
        out->hdr.flags = 0;
        set_out(out, DEVUI_RX_CONTROL, 0);
        return;
    case DEVUI_T_CONTRACT:
        if (cloud && !find_tlv(payload, plen, DEVUI_TLV_CONTRACT_ID, &tlv0)) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
            return;
        }
        set_out(out, DEVUI_RX_CONTROL, 0);
        return;
    case DEVUI_T_OWNER_CHANGED: {
        /* a generation is never 0 (§13b.1): 4400, and no event */
        devui_tlv_t t;
        if (!find_tlv(payload, plen, DEVUI_TLV_OWNER_GEN, &t) || devui_get_u32(t.value) == 0u) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
            return;
        }
        set_out(out, DEVUI_RX_CONTROL, 0);
        return;
    }
    case DEVUI_T_OWNER_KEY: {
        /* a sequence is never 0 (§13c.8, A1): 4400 */
        devui_tlv_t t;
        if (!find_tlv(payload, plen, DEVUI_TLV_OWNER_KEY_SEQ, &t) || devui_get_u32(t.value) == 0u) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
            return;
        }
        set_out(out, DEVUI_RX_CONTROL, 0);
        return;
    }
    case DEVUI_T_PREFS:
        /* the account's preferences (§13l.2, §13l.3, P83): each text by its rule, the POSIX_TZ by its grammar; a
         * refused one changes nothing on the device (the caller's ERROR 4400) */
        if (!devui_prefs_parse(payload, plen, NULL)) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
            return;
        }
        set_out(out, DEVUI_RX_CONTROL, 0);
        return;
    case DEVUI_T_AUDIT: {
        /* the text of a business event (F3, §13c, P64): not empty, UTF-8, no control character */
        devui_tlv_t t;
        if (!find_tlv(payload, plen, DEVUI_TLV_AUDIT_TEXT, &t) || !devui_audit_text_ok(t.value, t.len)) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
            return;
        }
        set_out(out, DEVUI_RX_CONTROL, 0);
        return;
    }
    case DEVUI_T_NOTIFY: {
        /* the phone's notice (P96): a text by the AUDIT's rule, or a kind at least (the vault mode's form). An unknown
         * level and a route out of the grammar pass: the gateway takes them as a notice and as the first screen */
        devui_tlv_t t;
        bool text = find_tlv(payload, plen, DEVUI_TLV_NOTIFY_TEXT, &t);
        if (text ? !devui_line_ok(t.value, t.len, DEVUI_NOTIFY_TEXT_MAX, NULL)
                 : !find_tlv(payload, plen, DEVUI_TLV_NOTIFY_KIND, &t)) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
            return;
        }
        set_out(out, DEVUI_RX_CONTROL, 0);
        return;
    }
    case DEVUI_T_PHONE_EVENT: {
        /* what happened on a phone (P96): the reference, when it comes, is printable ASCII (the app gets it as a text) */
        devui_tlv_t t;
        uint16_t i;
        if (find_tlv(payload, plen, DEVUI_TLV_PHONE_REF, &t)) {
            for (i = 0; i < t.len; i++) {
                if (t.value[i] <= 0x20u || t.value[i] >= 0x7Fu) {
                    set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
                    return;
                }
            }
        }
        set_out(out, DEVUI_RX_CONTROL, 0);
        return;
    }
    case DEVUI_T_PAIR: {
        int v = pair_check(cloud, payload, plen);
        if (v < 0) {
            set_out(out, DEVUI_RX_IGNORE, 0); /* an unknown operation; its payload stays for the caller's log */
            return;
        }
        if (v == 0) {
            set_out(out, DEVUI_RX_ERROR, DEVUI_CODE_BAD_FRAME);
            return;
        }
        set_out(out, DEVUI_RX_CONTROL, 0);
        return;
    }
    default:
        set_out(out, DEVUI_RX_CONTROL, 0);
        return;
    }
}

/* --- the FW_ATTACH of a FW_OFFER (1.7.0; devui-1.md §13m.2), here and not in devui_fw.c since the 1.8.1: the receiver
 * of the core checks its form (fw_offer_ok), and an app with the core alone (no devui_ota component, which builds
 * devui_fw.c) must still link --------------------------------------------------------------------------------------- */

bool devui_fw_attach_name_ok(const uint8_t *name, size_t len)
{
    size_t i;
    if (name == NULL || len == 0u || len > DEVUI_FW_ATTACH_NAME_MAX || name[0] < 'a' || name[0] > 'z') {
        return false;
    }
    for (i = 0; i < len; i++) {
        uint8_t c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
    }
    return true;
}

bool devui_fw_attach_read(const uint8_t *v, size_t len, devui_fw_attach_t *out, uint8_t *n)
{
    static const char https[] = "https://";
    devui_fw_attach_t one[DEVUI_FW_ATTACH_MAX];
    size_t i = 1;
    uint8_t count, k, j;
    *n = 0;
    if (v == NULL || len < 1u || v[0] == 0u || v[0] > DEVUI_FW_ATTACH_MAX) {
        return false;
    }
    count = v[0];
    for (k = 0; k < count; k++) {
        devui_fw_attach_t *a = &one[k];
        size_t nl, vl, ul, x;
        memset(a, 0, sizeof *a);
        if (i + 1u > len) {
            return false;
        }
        nl = v[i++];
        if (nl > len - i || !devui_fw_attach_name_ok(v + i, nl)) {
            return false;
        }
        memcpy(a->name, v + i, nl);
        a->name_len = (uint8_t)nl;
        i += nl;
        if (i + 1u > len) {
            return false;
        }
        vl = v[i++];
        if (vl == 0u || vl > DEVUI_FW_VERSION_MAX || vl > len - i || memchr(v + i, 0, vl) != NULL) {
            return false;
        }
        memcpy(a->version, v + i, vl);
        a->version_len = (uint8_t)vl;
        i += vl;
        if (len - i < 4u + 32u + 2u) {
            return false;
        }
        a->size = devui_get_u32(v + i);
        memcpy(a->sha256, v + i + 4, 32);
        ul = devui_get_u16(v + i + 36);
        i += 38u;
        if (a->size == 0u || ul < DEVUI_FW_URL_MIN || ul > DEVUI_FW_URL_MAX || ul > len - i ||
            memcmp(v + i, https, sizeof https - 1u) != 0) {
            return false;
        }
        for (x = 0; x < ul; x++) {
            if (v[i + x] < 0x21u || v[i + x] > 0x7Eu) {
                return false;
            }
        }
        a->url = v + i;
        a->url_len = (uint16_t)ul;
        i += ul;
        for (j = 0; j < k; j++) {
            if (one[j].name_len == a->name_len && memcmp(one[j].name, a->name, nl) == 0) {
                return false; /* each name once */
            }
        }
    }
    if (i != len) {
        return false; /* nothing after the last entry */
    }
    if (out != NULL) {
        memcpy(out, one, (size_t)count * sizeof one[0]);
    }
    *n = count;
    return true;
}
