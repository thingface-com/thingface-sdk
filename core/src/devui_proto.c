#include "devui/devui_proto.h"

#include <string.h>

uint16_t devui_get_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (uint16_t)(p[1] << 8));
}

uint32_t devui_get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

uint64_t devui_get_u64(const uint8_t *p)
{
    return (uint64_t)devui_get_u32(p) | ((uint64_t)devui_get_u32(p + 4) << 32);
}

void devui_put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)(v >> 8);
}

void devui_put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)(v >> 24);
}

void devui_put_u64(uint8_t *p, uint64_t v)
{
    devui_put_u32(p, (uint32_t)(v & 0xFFFFFFFFu));
    devui_put_u32(p + 4, (uint32_t)(v >> 32));
}

bool devui_hdr_decode(const uint8_t *buf, size_t len, devui_hdr_t *out)
{
    if (len < DEVUI_HDR_SIZE) {
        return false;
    }
    out->type = buf[0];
    out->flags = buf[1];
    out->session = devui_get_u16(buf + 2);
    out->id = devui_get_u32(buf + 4);
    return true;
}

void devui_hdr_encode(const devui_hdr_t *h, uint8_t out[DEVUI_HDR_SIZE])
{
    out[0] = h->type;
    out[1] = h->flags;
    devui_put_u16(out + 2, h->session);
    devui_put_u32(out + 4, h->id);
}

void devui_tlv_iter_init(devui_tlv_iter_t *it, const uint8_t *payload, size_t len)
{
    it->p = payload;
    it->left = len;
}

devui_tlv_status_t devui_tlv_next(devui_tlv_iter_t *it, devui_tlv_t *out)
{
    uint16_t len;

    if (it->left == 0) {
        return DEVUI_TLV_END;
    }
    if (it->left < 3) {
        return DEVUI_TLV_TRUNCATED;
    }
    len = devui_get_u16(it->p + 1);
    if ((size_t)len > it->left - 3) {
        return DEVUI_TLV_TRUNCATED;
    }
    out->type = it->p[0];
    out->len = len;
    out->value = it->p + 3;
    it->p += 3 + (size_t)len;
    it->left -= 3 + (size_t)len;
    return DEVUI_TLV_OK;
}

bool devui_tlv_put(uint8_t *out, size_t cap, size_t *used, uint8_t type, const void *value, uint16_t len)
{
    if (*used > cap || cap - *used < 3 + (size_t)len) {
        return false;
    }
    out[*used] = type;
    devui_put_u16(out + *used + 1, len);
    if (len > 0) {
        memcpy(out + *used + 3, value, len);
    }
    *used += 3 + (size_t)len;
    return true;
}

bool devui_type_is_known(uint8_t type)
{
    switch (type) {
    case DEVUI_T_CHALLENGE:
    case DEVUI_T_HELLO:
    case DEVUI_T_HELLO_ACK:
    case DEVUI_T_SESSION_OPEN:
    case DEVUI_T_SESSION_CLOSE:
    case DEVUI_T_DATA:
    case DEVUI_T_ACK:
    case DEVUI_T_CREDIT:
    case DEVUI_T_BUNDLE_WANT:
    case DEVUI_T_BUNDLE_CHUNK:
    case DEVUI_T_BUNDLE_DONE:
    case DEVUI_T_PAIR:   /* F1, 1.1 */
    case DEVUI_T_UNPAIR: /* F1, 1.1 */
    case DEVUI_T_PARAMS:
    case DEVUI_T_GOAWAY:
    case DEVUI_T_AUDIT:         /* F3 (§13c): sent only; from the cloud, 4400 */
    case DEVUI_T_NOTIFY:        /* the phone's resources (P96): sent only; from the cloud, 4400 */
    case DEVUI_T_PHONE_EVENT:
    case DEVUI_T_OWNER_CHANGED: /* F2, 1.2 */
    case DEVUI_T_TRUST_ORDER:   /* F2, 1.2 */
    case DEVUI_T_CALL:          /* F3 B18 stage 4 (§13f): sent only; from the cloud, 4400 */
    case DEVUI_T_CALL_REPLY:    /* F3 B18 stage 4 (§13f) */
    case DEVUI_T_DB:            /* the simple database (§13k, P82): sent only; from the cloud, 4400 */
    case DEVUI_T_DB_REPLY:      /* the simple database (§13k, P82) */
    case DEVUI_T_OWNER_KEY:     /* F3, P72 */
    case DEVUI_T_PREFS:         /* the account's preferences (§13l, P83) */
    case DEVUI_T_FW_OFFER:      /* the firmware update (§13m, P87) */
    case DEVUI_T_FW_STATUS:     /* sent only; from the cloud, 4400 */
    case DEVUI_T_FW_WANT:       /* sent only; from the cloud, 4400 */
    case DEVUI_T_FW_CHUNK:
    case DEVUI_T_FETCH:       /* the requests through the cloud (§13o): sent only; from the cloud, 4400 */
    case DEVUI_T_FETCH_REPLY:
    case DEVUI_T_FETCH_CHUNK:
    case DEVUI_T_FETCH_WANT:  /* sent only; from the cloud, 4400 */
    case DEVUI_T_PUBLISH:     /* the binary contract (P95): sent only; the receiver knows the three only with it in use */
    case DEVUI_T_PUBLISH_ACK:
    case DEVUI_T_CONTRACT:
#ifdef DEVUI_DIRECT
    case DEVUI_T_RTC:
#endif
    case DEVUI_T_ERROR:
        return true;
    default:
        return false;
    }
}

/* Size of each known TLV: fixed > 0 is an exact size; fixed == 0 is text up to max bytes. */
typedef struct {
    uint8_t type;
    uint8_t fixed;
    uint16_t max; /* ORDER_OBJECT goes up to 4,093 B */
} tlv_rule_t;

/* With DEVUI_PGM the table lives in the flash (DEVUI_RODATA): devui_tlv_size_rule reads a rule at a time. */
static const tlv_rule_t tlv_rules[] DEVUI_RODATA = {
    {DEVUI_TLV_NONCE, 32, 0},
    {DEVUI_TLV_CONN_ID, 8, 0},
    {DEVUI_TLV_SERVER_TIME_MS, 8, 0},
    {DEVUI_TLV_PUBKEY, 65, 0},
    {DEVUI_TLV_SIGNATURE, 64, 0},
    {DEVUI_TLV_PREV_CONN_ID, 8, 0},
    {DEVUI_TLV_PROJECT_KEY, 0, 64},
    {DEVUI_TLV_PROVISION_TOKEN, 0, DEVUI_PROVISION_TOKEN_MAX},
    {DEVUI_TLV_PROTO_VERSION, 2, 0},
    {DEVUI_TLV_SDK_VERSION, 0, 32},
    {DEVUI_TLV_FW_VERSION, 0, 32},
    {DEVUI_TLV_PLATFORM_VERSION, 0, 32},
    {DEVUI_TLV_CHIP, 0, 16},
    {DEVUI_TLV_CHIP_REV, 2, 0},
    {DEVUI_TLV_KEY_STORE, 2, 0},
    {DEVUI_TLV_MAX_RX_FRAME, 2, 0},
    {DEVUI_TLV_MAX_RX_MSG, 4, 0},
    {DEVUI_TLV_SESSION_WINDOW, 4, 0},
    {DEVUI_TLV_MAX_TX_MSG, 4, 0},
    {DEVUI_TLV_MAX_SESSIONS, 1, 0},
    {DEVUI_TLV_OPTIONS, 4, 0},
    {DEVUI_TLV_ORDER_SEQ, 4, 0},
    {DEVUI_TLV_OWNER_KEY_SEQ, 4, 0},
    {DEVUI_TLV_BUNDLE_HASH, 32, 0},
    {DEVUI_TLV_BUNDLE_SIZE, 4, 0},
    {DEVUI_TLV_MANIFEST_HASH, 32, 0},
    {DEVUI_TLV_BUNDLE_SIG, DEVUI_BUNDLE_SIG_LEN, 0},
    {DEVUI_TLV_BUNDLE_STATUS, 1, 0},
    {DEVUI_TLV_OFFSET, 4, 0},
    {DEVUI_TLV_RESULT, 1, 0},
    {DEVUI_TLV_BOOT_ID, 4, 0},
    {DEVUI_TLV_RESET_REASON, 1, 0},
    {DEVUI_TLV_RECONNECTS, 4, 0},
    {DEVUI_TLV_HEAP_MIN, 4, 0},
    {DEVUI_TLV_STACK_SLACK, 4, 0},
    {DEVUI_TLV_LAST_DROP, 3, 0},
    {DEVUI_TLV_WIFI_RSSI, 1, 0},
    {DEVUI_TLV_PAIR_OP, 1, 0},
    {DEVUI_TLV_PAIR_CODE, 8, 0},
    {DEVUI_TLV_PAIR_TTL_S, 2, 0},
    {DEVUI_TLV_PAIR_PRESSES, 1, 0},
    {DEVUI_TLV_PAIR_RESULT, 1, 0},
    {DEVUI_TLV_OWNED, 1, 0},
    {DEVUI_TLV_PING_INTERVAL_S, 2, 0},
    {DEVUI_TLV_PONG_TIMEOUT_S, 2, 0},
    {DEVUI_TLV_BACKOFF_CEIL_MS, 4, 0},
    {DEVUI_TLV_RECONNECT_WINDOW_MS, 4, 0},
    {DEVUI_TLV_UPLINK_WINDOW, 4, 0},
    {DEVUI_TLV_MAX_TX_FRAME, 2, 0},
    {DEVUI_TLV_QUOTA_MSGS_PER_S, 2, 0},
    {DEVUI_TLV_QUOTA_BYTES_PER_S, 4, 0},
    {DEVUI_TLV_EFFECTIVE_SESSIONS, 1, 0},
    {DEVUI_TLV_UPDATE_ADVISED, 1, 0},
    {DEVUI_TLV_PAIR_BASE_URL, 0, 128},
    {DEVUI_TLV_REFUSAL, 1, 0},
    {DEVUI_TLV_OWNER_GEN, 4, 0},
    {DEVUI_TLV_OWNER_SIG, 72, 0},
    {DEVUI_TLV_QUOTA_KIND, 1, 0},
    {DEVUI_TLV_ROLE, 1, 0},
    {DEVUI_TLV_USER_PSEUDONYM, 8, 0},
    {DEVUI_TLV_REOPENED, 1, 0},
    {DEVUI_TLV_SESSION_KIND, 1, 0},
    {DEVUI_TLV_REASON, 2, 0},
    {DEVUI_TLV_ORDER_OBJECT, 0, DEVUI_TRUST_ORDER_MAX - 3u},
    {DEVUI_TLV_UNOWN_SIG, DEVUI_UNOWN_SIG_LEN, 0},
    {DEVUI_TLV_OWNER_KEY_POINT, 65, 0},
    {DEVUI_TLV_UNOWN_WIFI, DEVUI_UNOWN_SIG_LEN, 0},
    {DEVUI_TLV_CREDIT_BYTES, 4, 0},
    {DEVUI_TLV_ACK_LEVEL, 1, 0},
    {DEVUI_TLV_ERROR_CODE, 2, 0},
    {DEVUI_TLV_RETRY_AFTER_MS, 4, 0},
    {DEVUI_TLV_TEXT, 0, 128},
    {DEVUI_TLV_RECONNECT_WITHIN_MS, 4, 0},
    {DEVUI_TLV_AUDIT_TEXT, 0, DEVUI_AUDIT_TEXT_MAX}, /* empty, invalid UTF-8 or a control: the type's rule (rx) */
    {DEVUI_TLV_AUDIT_DEVICE_MS, 8, 0},
    {DEVUI_TLV_AUDIT_QUOTA, 4, 0},
    /* the phone's resources (P96): the text's rule is the type's (rx); the floors of 1 B are devui_tlv_size_ok's */
    {DEVUI_TLV_NOTIFY_TEXT, 0, DEVUI_NOTIFY_TEXT_MAX},
    {DEVUI_TLV_NOTIFY_KIND, 1, 0},
    {DEVUI_TLV_NOTIFY_LEVEL, 1, 0},
    {DEVUI_TLV_NOTIFY_ROUTE, 0, DEVUI_ROUTE_MAX},
    {DEVUI_TLV_NOTIFY_QUOTA, DEVUI_NOTIFY_QUOTA_LEN, 0},
    {DEVUI_TLV_PHONE_KIND, 1, 0},
    {DEVUI_TLV_PHONE_REF, 0, DEVUI_PHONE_REF_MAX},
    {DEVUI_TLV_PHONE_AT_MS, 8, 0},
    /* the binary contract (P95): the floors and the multiples are devui_tlv_size_ok's */
    {DEVUI_TLV_PUBLISH_QUOTA, 4, 0},
    {DEVUI_TLV_CONTRACT_ID, 0, DEVUI_CONTRACT_ID_MAX},
    {DEVUI_TLV_HISTORY_BASE, 20, 0},
    {DEVUI_TLV_HISTORY_LIMITS, 8, 0},
    {DEVUI_TLV_CONTRACT_RESULT, 1, 0},
    {DEVUI_TLV_CONTRACT_RATES, DEVUI_CONTRACT_RATES_LEN, 0},
    {DEVUI_TLV_WATCH, 1, 0},
    {DEVUI_TLV_WANT_WHOLE, 0, 0},
    {DEVUI_TLV_HISTORY_ACK, 0, DEVUI_HISTORY_ACK_LEN * DEVUI_HISTORY_ACKS_MAX},
    {DEVUI_TLV_WANT_ACTIONS, 1, 0},
    {DEVUI_TLV_CONTRACT_FORMAT, 1, 0},
    /* the call of one device to another (F3 B18 stage 4, §13f): an empty alias or one with another byte is the type's
     * rule (rx), as a CALL_ID of 0 */
    {DEVUI_TLV_CALL_ALIAS, 0, DEVUI_CALL_ALIAS_MAX},
    {DEVUI_TLV_CALL_FLAGS, 1, 0},
    {DEVUI_TLV_CALL_TIMEOUT_MS, 4, 0},
    {DEVUI_TLV_CALL_DATA, 0, DEVUI_CALL_DATA_MAX},
    {DEVUI_TLV_CALL_RESULT, 1, 0},
    {DEVUI_TLV_CALL_ID, 4, 0},
    /* the simple database (§13k, P82): an empty DB_QUERY and a DB_ID of 0 are the type's rule (rx); the DB_ANSWER's
     * ceiling is the MAX_RX_MSG, checked on the reassembled DB_REPLY */
    {DEVUI_TLV_DB_QUERY, 0, DEVUI_DB_QUERY_MAX},
    {DEVUI_TLV_DB_ID, 4, 0},
    {DEVUI_TLV_DB_RESULT, 1, 0},
    {DEVUI_TLV_DB_ANSWER, 0, 0xFFFFu},
    /* the account's preferences (§13l.2, P83): an empty one, or one short of its minimum, is the type's rule (rx) */
    {DEVUI_TLV_TIME_ZONE, 0, DEVUI_TIME_ZONE_MAX},
    {DEVUI_TLV_POSIX_TZ, 0, DEVUI_POSIX_TZ_MAX},
    {DEVUI_TLV_LOCALE, 0, DEVUI_LOCALE_MAX},
    /* the firmware update (§13m, P87): the narrower sizes of each frame are devui_tlv_size_ok's, and the values (a
     * release of 0, a progress above 100, a URL not https) the type's rule (rx) */
    {DEVUI_TLV_FW_CAPS, 4, 0},
    {DEVUI_TLV_FW_PARTITION, 0, DEVUI_FW_PARTITION_MAX},
    {DEVUI_TLV_FW_SPACE, 4, 0},
    {DEVUI_TLV_FW_KEY_ID, 0, DEVUI_FW_KEY_ID_LEN * DEVUI_FW_KEYS_MAX},
    {DEVUI_TLV_FW_LAST, 6, 0},
    {DEVUI_TLV_FW_RELEASE, 4, 0},
    {DEVUI_TLV_FW_SECURITY_VERSION, 4, 0},
    {DEVUI_TLV_FW_MODE, 1, 0},
    {DEVUI_TLV_FW_URL, 0, DEVUI_FW_URL_MAX},
    {DEVUI_TLV_FW_ATTACH, 0, DEVUI_FW_ATTACH_TLV_MAX},
    {DEVUI_TLV_FW_SIZE, 4, 0},
    {DEVUI_TLV_FW_SHA256, 32, 0},
    {DEVUI_TLV_FW_STATE, 1, 0},
    {DEVUI_TLV_FW_REASON, 1, 0},
    {DEVUI_TLV_FW_PROGRESS, 1, 0},
    {DEVUI_TLV_FW_ERROR, 1, 0},
    {DEVUI_TLV_FW_DETAIL, 4, 0},
    /* the requests through the cloud (§13o): the floors of 1 B (9 of the URL) are devui_tlv_size_ok's, the form of the
     * headers and the values (a URL not https, a body in a GET, an id of 0) the type's rule (rx) */
    {DEVUI_TLV_FETCH_QUOTA, 4, 0},
    {DEVUI_TLV_FETCH_URL, 0, DEVUI_FETCH_URL_MAX},
    {DEVUI_TLV_FETCH_METHOD, 1, 0},
    {DEVUI_TLV_FETCH_HEADERS, 0, DEVUI_FETCH_HEADERS_MAX},
    {DEVUI_TLV_FETCH_BODY, 0, DEVUI_FETCH_BODY_MAX},
    {DEVUI_TLV_FETCH_TAG, 32, 0},
    {DEVUI_TLV_FETCH_MAX, 4, 0},
    {DEVUI_TLV_FETCH_ID, 4, 0},
    {DEVUI_TLV_FETCH_RESULT, 1, 0},
    {DEVUI_TLV_FETCH_STATUS, 2, 0},
    {DEVUI_TLV_FETCH_TYPE, 0, DEVUI_FETCH_TYPE_MAX},
    {DEVUI_TLV_FETCH_SIZE, 4, 0},
    {DEVUI_TLV_FETCH_LOCATION, 0, DEVUI_FETCH_LOCATION_MAX},
    {DEVUI_TLV_FETCH_FLAGS, 1, 0},
#ifdef DEVUI_DIRECT
    /* the direct channel (§13p, P90): what each operation asks for is the port's to check */
    {DEVUI_TLV_RTC_OP, 1, 0},
    {DEVUI_TLV_RTC_CHANNEL, DEVUI_RTC_CHANNEL_LEN, 0},
    {DEVUI_TLV_RTC_KIND, 1, 0},
    {DEVUI_TLV_RTC_LEASE_S, 2, 0},
    {DEVUI_TLV_RTC_ICE, 0, DEVUI_RTC_ICE_MAX},
    {DEVUI_TLV_RTC_SDP, 0, DEVUI_RTC_SDP_MAX},
    {DEVUI_TLV_RTC_CANDIDATE, 0, DEVUI_RTC_CANDIDATE_MAX},
    {DEVUI_TLV_RTC_RESULT, 1, 0},
    {DEVUI_TLV_RTC_ATTEMPT, 2, 0},
    {DEVUI_TLV_CAN_SEND, 1, 0},
#endif
};

bool devui_tlv_size_ok(uint8_t frame_type, uint8_t tlv_type, uint16_t len)
{
    uint16_t fixed, max;
    if (!devui_tlv_size_rule(tlv_type, &fixed, &max) || (fixed != 0 ? len != fixed : len > max)) {
        return false;
    }
    switch (tlv_type) {
    case DEVUI_TLV_FW_KEY_ID: /* one fingerprint in the FW_OFFER, 1 to 4 in the HELLO (§13m.1, §13m.2) */
        return frame_type == DEVUI_T_FW_OFFER ? len == DEVUI_FW_KEY_ID_LEN
                                              : len >= DEVUI_FW_KEY_ID_LEN && len % DEVUI_FW_KEY_ID_LEN == 0u;
    case DEVUI_TLV_FW_PARTITION:
        return len >= 1u;
    case DEVUI_TLV_FW_URL:
        return len >= DEVUI_FW_URL_MIN;
    case DEVUI_TLV_FW_ATTACH:
        return len >= 1u;
    case DEVUI_TLV_FETCH_URL:
        return len >= DEVUI_FETCH_URL_MIN;
    case DEVUI_TLV_CONTRACT_ID:
        return len >= DEVUI_CONTRACT_ID_MIN;
    case DEVUI_TLV_HISTORY_ACK:
        return len != 0u && len % DEVUI_HISTORY_ACK_LEN == 0u;
    case DEVUI_TLV_FETCH_HEADERS:
    case DEVUI_TLV_FETCH_BODY:
    case DEVUI_TLV_FETCH_TYPE:
    case DEVUI_TLV_FETCH_LOCATION:
    case DEVUI_TLV_NOTIFY_ROUTE:
    case DEVUI_TLV_PHONE_REF:
        return len >= 1u;
    default:
        return true;
    }
}

bool devui_tlv_size_rule(uint8_t tlv_type, uint16_t *fixed, uint16_t *max)
{
    size_t i;
    for (i = 0; i < sizeof tlv_rules / sizeof tlv_rules[0]; i++) {
        tlv_rule_t r;
        DEVUI_CONST_READ(&r, &tlv_rules[i], sizeof r);
        if (r.type == tlv_type) {
            *fixed = r.fixed;
            *max = r.max;
            return true;
        }
    }
    return false;
}

static bool in_range(uint8_t v, uint8_t lo, uint8_t hi)
{
    return v >= lo && v <= hi;
}

bool devui_tlv_allowed(uint8_t frame_type, uint8_t t)
{
    uint16_t fixed, max;
    if (!devui_tlv_size_rule(t, &fixed, &max)) {
        return false;
    }
    switch (frame_type) {
    case DEVUI_T_CHALLENGE:
        return in_range(t, DEVUI_TLV_NONCE, DEVUI_TLV_SERVER_TIME_MS);
    case DEVUI_T_HELLO:
        return in_range(t, DEVUI_TLV_PUBKEY, DEVUI_TLV_PROVISION_TOKEN) ||
               in_range(t, DEVUI_TLV_PROTO_VERSION, DEVUI_TLV_KEY_STORE) ||
               in_range(t, DEVUI_TLV_MAX_RX_FRAME, DEVUI_TLV_OWNER_KEY_SEQ) ||
               in_range(t, DEVUI_TLV_BUNDLE_HASH, DEVUI_TLV_BUNDLE_SIG) ||
               in_range(t, DEVUI_TLV_BOOT_ID, DEVUI_TLV_STACK_SLACK) || t == DEVUI_TLV_LAST_DROP ||
               t == DEVUI_TLV_WIFI_RSSI || in_range(t, DEVUI_TLV_FW_CAPS, DEVUI_TLV_FW_SECURITY_VERSION);
    case DEVUI_T_HELLO_ACK:
        return t == DEVUI_TLV_BUNDLE_STATUS || t == DEVUI_TLV_OFFSET ||
               in_range(t, DEVUI_TLV_OWNED, DEVUI_TLV_UPDATE_ADVISED) || t == DEVUI_TLV_PAIR_BASE_URL ||
               t == DEVUI_TLV_REFUSAL || t == DEVUI_TLV_OWNER_GEN || t == DEVUI_TLV_OWNER_SIG ||
               t == DEVUI_TLV_AUDIT_QUOTA || t == DEVUI_TLV_UNOWN_SIG || t == DEVUI_TLV_UNOWN_WIFI ||
               t == DEVUI_TLV_FETCH_QUOTA || t == DEVUI_TLV_PUBLISH_QUOTA || t == DEVUI_TLV_NOTIFY_QUOTA;
    case DEVUI_T_PAIR:
        return in_range(t, DEVUI_TLV_PAIR_OP, DEVUI_TLV_PAIR_RESULT);
    case DEVUI_T_SESSION_OPEN:
        return in_range(t, DEVUI_TLV_ROLE, DEVUI_TLV_SESSION_KIND);
    case DEVUI_T_SESSION_CLOSE:
        return t == DEVUI_TLV_REASON;
    case DEVUI_T_ACK:
        return t == DEVUI_TLV_ACK_LEVEL;
    case DEVUI_T_CREDIT:
        return t == DEVUI_TLV_CREDIT_BYTES;
    case DEVUI_T_BUNDLE_WANT:
        return t == DEVUI_TLV_OFFSET;
    case DEVUI_T_BUNDLE_DONE: /* RETRY_AFTER_MS with the RESULT 5, try later (spec §13j, P81) */
        return t == DEVUI_TLV_RESULT || t == DEVUI_TLV_RETRY_AFTER_MS;
    case DEVUI_T_PARAMS:
        return in_range(t, DEVUI_TLV_PING_INTERVAL_S, DEVUI_TLV_UPDATE_ADVISED);
    case DEVUI_T_GOAWAY:
        return t == DEVUI_TLV_RECONNECT_WITHIN_MS;
    case DEVUI_T_OWNER_CHANGED:
        return t == DEVUI_TLV_OWNER_GEN || t == DEVUI_TLV_OWNER_SIG;
    case DEVUI_T_TRUST_ORDER:
        return t == DEVUI_TLV_ORDER_OBJECT;
    case DEVUI_T_UNPAIR: /* the device's signature (F3 T4.13, P75, §6.4) */
        return t == DEVUI_TLV_SIGNATURE;
    case DEVUI_T_OWNER_KEY:
        return t == DEVUI_TLV_OWNER_KEY_POINT || t == DEVUI_TLV_OWNER_KEY_SEQ || t == DEVUI_TLV_OWNER_SIG;
    case DEVUI_T_AUDIT:
        return t == DEVUI_TLV_AUDIT_TEXT || t == DEVUI_TLV_AUDIT_DEVICE_MS;
    case DEVUI_T_NOTIFY: /* recursos-1.md §2 */
        return in_range(t, DEVUI_TLV_NOTIFY_TEXT, DEVUI_TLV_NOTIFY_ROUTE);
    case DEVUI_T_PHONE_EVENT: /* §4 */
        return in_range(t, DEVUI_TLV_PHONE_KIND, DEVUI_TLV_PHONE_AT_MS) || t == DEVUI_TLV_USER_PSEUDONYM;
    case DEVUI_T_CALL:
        return in_range(t, DEVUI_TLV_CALL_ALIAS, DEVUI_TLV_CALL_DATA);
    case DEVUI_T_CALL_REPLY:
        return t == DEVUI_TLV_CALL_ID || t == DEVUI_TLV_CALL_RESULT || t == DEVUI_TLV_CALL_FLAGS ||
               t == DEVUI_TLV_CALL_DATA || t == DEVUI_TLV_RETRY_AFTER_MS;
    case DEVUI_T_DB:
        return t == DEVUI_TLV_DB_QUERY;
    case DEVUI_T_DB_REPLY:
        return in_range(t, DEVUI_TLV_DB_ID, DEVUI_TLV_DB_ANSWER) || t == DEVUI_TLV_RETRY_AFTER_MS;
    case DEVUI_T_PREFS:
        return in_range(t, DEVUI_TLV_TIME_ZONE, DEVUI_TLV_LOCALE);
    case DEVUI_T_FW_OFFER: /* §13m.2 */
        return t == DEVUI_TLV_FW_RELEASE || t == DEVUI_TLV_FW_MODE || t == DEVUI_TLV_FW_SIZE ||
               t == DEVUI_TLV_FW_SHA256 || t == DEVUI_TLV_FW_SECURITY_VERSION || t == DEVUI_TLV_FW_KEY_ID ||
               t == DEVUI_TLV_FW_VERSION || t == DEVUI_TLV_FW_URL || t == DEVUI_TLV_FW_ATTACH;
    case DEVUI_T_FW_STATUS: /* §13m.3 */
        return t == DEVUI_TLV_FW_RELEASE || in_range(t, DEVUI_TLV_FW_STATE, DEVUI_TLV_FW_DETAIL) ||
               t == DEVUI_TLV_RETRY_AFTER_MS || t == DEVUI_TLV_TEXT;
    case DEVUI_T_FW_WANT: /* §13m.4 */
        return t == DEVUI_TLV_FW_RELEASE || t == DEVUI_TLV_OFFSET || t == DEVUI_TLV_CREDIT_BYTES;
    case DEVUI_T_FETCH: /* §13o.2 */
        return in_range(t, DEVUI_TLV_FETCH_URL, DEVUI_TLV_FETCH_MAX) || t == DEVUI_TLV_CREDIT_BYTES;
    case DEVUI_T_FETCH_REPLY:
        return t == DEVUI_TLV_FETCH_TAG || in_range(t, DEVUI_TLV_FETCH_ID, DEVUI_TLV_FETCH_LOCATION) ||
               t == DEVUI_TLV_RETRY_AFTER_MS;
    case DEVUI_T_PUBLISH_ACK: /* contrato-1.md §5 */
        return t == DEVUI_TLV_HISTORY_ACK || t == DEVUI_TLV_RETRY_AFTER_MS;
    case DEVUI_T_CONTRACT: /* §4 */
        return in_range(t, DEVUI_TLV_CONTRACT_ID, DEVUI_TLV_WANT_WHOLE) || t == DEVUI_TLV_WANT_ACTIONS ||
               t == DEVUI_TLV_CONTRACT_FORMAT;
    case DEVUI_T_FETCH_WANT: /* §13o.4 */
        return t == DEVUI_TLV_FETCH_ID || t == DEVUI_TLV_OFFSET || t == DEVUI_TLV_CREDIT_BYTES ||
               t == DEVUI_TLV_FETCH_FLAGS;
#ifdef DEVUI_DIRECT
    case DEVUI_T_RTC: /* §13p.2 */
        return in_range(t, DEVUI_TLV_RTC_OP, DEVUI_TLV_RTC_ATTEMPT) || t == DEVUI_TLV_REASON || t == DEVUI_TLV_CAN_SEND ||
               t == DEVUI_TLV_QUOTA_KIND || t == DEVUI_TLV_RETRY_AFTER_MS;
#endif
    case DEVUI_T_ERROR:
        return in_range(t, DEVUI_TLV_ERROR_CODE, DEVUI_TLV_TEXT) || t == DEVUI_TLV_QUOTA_KIND;
    default:
        return false;
    }
}

bool devui_call_alias_ok(const uint8_t *s, size_t len)
{
    size_t i;
    if (s == NULL || len == 0u || len > DEVUI_CALL_ALIAS_MAX) {
        return false;
    }
    for (i = 0; i < len; i++) {
        uint8_t b = s[i];
        if (!((b >= 'a' && b <= 'z') || (b >= '0' && b <= '9') || b == '-')) {
            return false;
        }
    }
    return true;
}

bool devui_audit_text_ok(const uint8_t *s, size_t len)
{
    return devui_line_ok(s, len, DEVUI_AUDIT_TEXT_MAX, NULL);
}

bool devui_line_ok(const uint8_t *s, size_t len, size_t max, size_t *chars)
{
    size_t i = 0, count = 0;
    if (s == NULL || len == 0u || len > max) {
        return false;
    }
    while (i < len) {
        uint8_t b = s[i];
        uint32_t cp;
        size_t n, k;
        if (b < 0x80u) {
            cp = b;
            n = 1;
        } else if (b >= 0xC2u && b <= 0xDFu) { /* C0 and C1 would be overlong */
            cp = b & 0x1Fu;
            n = 2;
        } else if (b >= 0xE0u && b <= 0xEFu) {
            cp = b & 0x0Fu;
            n = 3;
        } else if (b >= 0xF0u && b <= 0xF4u) {
            cp = b & 0x07u;
            n = 4;
        } else {
            return false; /* a continuation first, an overlong lead, or above U+10FFFF */
        }
        if (len - i < n) {
            return false; /* cut in the middle of a character */
        }
        for (k = 1; k < n; k++) {
            if ((s[i + k] & 0xC0u) != 0x80u) {
                return false;
            }
            cp = (cp << 6) | (s[i + k] & 0x3Fu);
        }
        if ((n == 3 && cp < 0x800u) || (n == 4 && (cp < 0x10000u || cp > 0x10FFFFu)) ||
            (cp >= 0xD800u && cp <= 0xDFFFu)) {
            return false; /* overlong, above the last code point, or a surrogate */
        }
        if (cp < 0x20u || (cp >= 0x7Fu && cp <= 0x9Fu)) {
            return false; /* a control character: C0, DEL, C1 */
        }
        if (cp == 0x2028u || cp == 0x2029u || cp == 0x061Cu || cp == 0x200Eu || cp == 0x200Fu ||
            (cp >= 0x202Au && cp <= 0x202Eu) || (cp >= 0x2066u && cp <= 0x2069u) || cp == 0xFEFFu) {
            /* a line or paragraph separator, a bidirectional control (all of Unicode's Bidi_Control), the BOM (answer
             * 14 of 26/10); the zero width joiner U+200D of the emoji stays text */
            return false;
        }
        i += n;
        count++;
    }
    if (chars != NULL) {
        *chars = count;
    }
    return true;
}

static bool hex_digit(uint8_t b)
{
    return (b >= '0' && b <= '9') || (b >= 'a' && b <= 'f') || (b >= 'A' && b <= 'F');
}

/* what comes after a route's first '/' */
static bool route_rest_ok(const uint8_t *s, size_t len)
{
    size_t i;
    if (len > DEVUI_ROUTE_MAX - 1u || (len != 0u && s[0] == '/')) {
        return false;
    }
    for (i = 0; i < len; i++) {
        uint8_t b = s[i];
        if (b <= 0x20u || b >= 0x7Fu || b == '"' || b == '\'' || b == '`' || b == '#' || b == '&' || b == '<' ||
            b == '>' || b == '?' || b == '\\') {
            return false;
        }
        if (b == '%') {
            if (len - i < 3u || !hex_digit(s[i + 1u]) || !hex_digit(s[i + 2u])) {
                return false;
            }
            i += 2u;
        }
    }
    return true;
}

bool devui_route_ok(const uint8_t *s, size_t len)
{
    return s != NULL && len != 0u && s[0] == '/' && route_rest_ok(s + 1, len - 1u);
}

bool devui_route_app_ok(const uint8_t *s, size_t len, bool *slash)
{
    *slash = s != NULL && len != 0u && s[0] != '/';
    return *slash ? route_rest_ok(s, len) : devui_route_ok(s, len);
}

/* --- the account's preferences (T20.1 of the time zone, spec §13l, P83) ------------------------------------------ */

static bool ascii_alpha(uint8_t b)
{
    return (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z');
}

static bool ascii_digit(uint8_t b)
{
    return b >= '0' && b <= '9';
}

bool devui_time_zone_ok(const uint8_t *s, size_t len)
{
    size_t i;
    bool part_start = true; /* the next byte begins a part: a letter, never '/' (none first, last or doubled) */
    if (s == NULL || len == 0u || len > DEVUI_TIME_ZONE_MAX) {
        return false;
    }
    for (i = 0; i < len; i++) {
        uint8_t b = s[i];
        if (part_start) {
            if (!ascii_alpha(b)) {
                return false;
            }
            part_start = false;
        } else if (b == '/') {
            part_start = true;
        } else if (!(ascii_alpha(b) || ascii_digit(b) || b == '_' || b == '+' || b == '-')) {
            return false; /* a '.', a space, anything else */
        }
    }
    return !part_start;
}

bool devui_locale_ok(const uint8_t *s, size_t len)
{
    size_t i = 0;
    if (s == NULL || len < 2u || len > DEVUI_LOCALE_MAX) {
        return false;
    }
    while (i < len && s[i] >= 'a' && s[i] <= 'z') {
        i++;
    }
    if (i < 2u || i > 3u) {
        return false;
    }
    while (i < len) {
        size_t n = 0;
        if (s[i] != '-') {
            return false;
        }
        i++;
        while (i < len && (ascii_alpha(s[i]) || ascii_digit(s[i]))) {
            i++;
            n++;
        }
        if (n < 2u || n > 8u) {
            return false;
        }
    }
    return true;
}

/* The POSIX TZ rule (§13l.3): a cursor over its bytes. */
typedef struct {
    const uint8_t *s;
    size_t len;
    size_t i;
} tz_cur_t;

static int tz_peek(const tz_cur_t *c)
{
    return c->i < c->len ? (int)c->s[c->i] : -1;
}

/* std or dst: 3 to 6 letters, or <3 to 6 of A-Z a-z 0-9 + -> (6: {_POSIX_TZNAME_MAX}, above which a libc may cut the
 * name or refuse it without a word, and zic warns) */
static bool tz_name(tz_cur_t *c)
{
    size_t n = 0;
    if (tz_peek(c) == '<') {
        c->i++;
        while (c->i < c->len &&
               (ascii_alpha(c->s[c->i]) || ascii_digit(c->s[c->i]) || c->s[c->i] == '+' || c->s[c->i] == '-')) {
            c->i++;
            n++;
        }
        if (tz_peek(c) != '>') {
            return false; /* unclosed, or another byte inside */
        }
        c->i++;
        return n >= 3u && n <= 6u;
    }
    while (c->i < c->len && ascii_alpha(c->s[c->i])) {
        c->i++;
        n++;
    }
    return n >= 3u && n <= 6u;
}

/* 1 to max_digits digits, of lo to hi */
static bool tz_num(tz_cur_t *c, unsigned max_digits, unsigned lo, unsigned hi)
{
    unsigned v = 0, n = 0;
    while (c->i < c->len && ascii_digit(c->s[c->i])) {
        if (++n > max_digits) {
            return false;
        }
        v = v * 10u + (unsigned)(c->s[c->i] - '0');
        c->i++;
    }
    return n >= 1u && v >= lo && v <= hi;
}

/* mm or ss: exactly 2 digits, 00 to 59 */
static bool tz_two(tz_cur_t *c)
{
    if (c->len - c->i < 2u || !ascii_digit(c->s[c->i]) || !ascii_digit(c->s[c->i + 1u])) {
        return false;
    }
    if ((unsigned)(c->s[c->i] - '0') * 10u + (unsigned)(c->s[c->i + 1u] - '0') > 59u) {
        return false;
    }
    c->i += 2u;
    return true;
}

/* [+|-] h [:mm [:ss]], h of 1 to hour_digits digits, at most hour_max: the offset (2, 24) and the time (3, 167) */
static bool tz_hms(tz_cur_t *c, unsigned hour_digits, unsigned hour_max)
{
    int p = tz_peek(c);
    if (p == '+' || p == '-') {
        c->i++;
    }
    if (!tz_num(c, hour_digits, 0u, hour_max)) {
        return false;
    }
    if (tz_peek(c) == ':') {
        c->i++;
        if (!tz_two(c)) {
            return false;
        }
        if (tz_peek(c) == ':') {
            c->i++;
            if (!tz_two(c)) {
                return false;
            }
        }
    }
    return true;
}

/* date [/ time]: Jn (1 to 365), n (0 to 365) or Mm.w.d (1 to 12, 1 to 5, 0 to 6) */
static bool tz_rule_date(tz_cur_t *c)
{
    int p = tz_peek(c);
    bool ok;
    if (p == 'J') {
        c->i++;
        ok = tz_num(c, 3u, 1u, 365u);
    } else if (p == 'M') {
        c->i++;
        ok = tz_num(c, 2u, 1u, 12u) && tz_peek(c) == '.';
        if (ok) {
            c->i++;
            ok = tz_num(c, 1u, 1u, 5u) && tz_peek(c) == '.';
        }
        if (ok) {
            c->i++;
            ok = tz_num(c, 1u, 0u, 6u);
        }
    } else {
        ok = tz_num(c, 3u, 0u, 365u);
    }
    if (ok && tz_peek(c) == '/') {
        c->i++;
        ok = tz_hms(c, 3u, 167u); /* RFC 8536 §3.3.1: up to 167 h, with a sign */
    }
    return ok;
}

bool devui_posix_tz_ok(const uint8_t *s, size_t len)
{
    tz_cur_t c;
    size_t i;
    int p;
    if (s == NULL || len == 0u || len > DEVUI_POSIX_TZ_MAX) {
        return false;
    }
    for (i = 0; i < len; i++) {
        if (s[i] < 0x21u || s[i] > 0x7Eu) {
            return false; /* a control, a space, a byte out of the ASCII */
        }
    }
    c.s = s;
    c.len = len;
    c.i = 0;
    if (!tz_name(&c) || !tz_hms(&c, 2u, 24u)) {
        return false;
    }
    if (c.i == len) {
        return true; /* no summer time */
    }
    if (!tz_name(&c)) {
        return false;
    }
    p = tz_peek(&c);
    if ((p == '+' || p == '-' || (p >= '0' && p <= '9')) && !tz_hms(&c, 2u, 24u)) {
        return false;
    }
    /* the summer time needs both dates (§13l.3: the footer of a TZif always has them) */
    if (tz_peek(&c) != ',') {
        return false;
    }
    c.i++;
    if (!tz_rule_date(&c) || tz_peek(&c) != ',') {
        return false;
    }
    c.i++;
    return tz_rule_date(&c) && c.i == len; /* nothing after the rule */
}

static void prefs_copy(char *dst, const devui_tlv_t *t)
{
    memcpy(dst, t->value, t->len);
    dst[t->len] = '\0';
}

bool devui_prefs_parse(const uint8_t *payload, size_t len, devui_prefs_frame_t *out)
{
    devui_tlv_iter_t it;
    devui_tlv_t t, tz, px, lc;
    devui_tlv_status_t st;
    bool has_tz = false, has_px = false, has_lc = false;
    memset(&tz, 0, sizeof tz);
    memset(&px, 0, sizeof px);
    memset(&lc, 0, sizeof lc);
    devui_tlv_iter_init(&it, payload, len);
    while ((st = devui_tlv_next(&it, &t)) == DEVUI_TLV_OK) {
        bool *seen;
        devui_tlv_t *slot;
        if (t.type == DEVUI_TLV_TIME_ZONE) {
            seen = &has_tz, slot = &tz;
        } else if (t.type == DEVUI_TLV_POSIX_TZ) {
            seen = &has_px, slot = &px;
        } else if (t.type == DEVUI_TLV_LOCALE) {
            seen = &has_lc, slot = &lc;
        } else {
            continue; /* unknown, or known in another frame: ignored (§4) */
        }
        if (*seen) {
            return false; /* repeated, even with the same value (P6) */
        }
        *seen = true;
        *slot = t;
    }
    if (st == DEVUI_TLV_TRUNCATED || !has_tz || !has_px || !has_lc) {
        return false;
    }
    if (!devui_time_zone_ok(tz.value, tz.len) || !devui_posix_tz_ok(px.value, px.len) ||
        !devui_locale_ok(lc.value, lc.len)) {
        return false;
    }
    if (out != NULL) {
        prefs_copy(out->time_zone, &tz);
        prefs_copy(out->posix_tz, &px);
        prefs_copy(out->locale, &lc);
    }
    return true;
}
