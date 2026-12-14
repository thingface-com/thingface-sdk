/* Improv's parsing and decisions, with no ESP-IDF header (improv_proto.h; tests/test_improv.c). */

#include "improv_proto.h"

#include <string.h>

bool improv_wifi_parse(const uint8_t *d, size_t len, uint8_t ssid[32], size_t *ssid_len, uint8_t password[64])
{
    size_t sl, pl;
    if (d == NULL || len < 2) {
        return false;
    }
    sl = d[0];
    if (sl > 32 || sl + 1u >= len) { /* the password's length byte must follow the SSID */
        return false;
    }
    pl = d[1 + sl];
    if (pl > 63 || sl + 2u + pl > len) {
        return false;
    }
    memset(ssid, 0, 32);
    memcpy(ssid, d + 1, sl);
    memcpy(password, d + 2 + sl, pl);
    password[pl] = '\0';
    *ssid_len = sl;
    return true;
}

size_t improv_ble_rx_byte(improv_ble_rx_t *r, uint8_t b)
{
    if (r->n >= sizeof r->p) { /* never with the length byte bounding it; kept for a struct not zeroed */
        r->n = 0;
    }
    r->p[r->n++] = b;
    if (r->n >= 2 && r->n == r->p[1] + 3u) {
        size_t whole = r->n;
        r->n = 0;
        return whole;
    }
    return 0;
}

bool improv_ble_rpc_valid(const uint8_t *p, size_t n)
{
    uint8_t sum = 0;
    if (n < 3 || n > IMPROV_BLE_PACKET_MAX || p[1] + 3u != n) {
        return false;
    }
    for (size_t i = 0; i + 1 < n; i++) {
        sum = (uint8_t)(sum + p[i]);
    }
    return sum == p[n - 1];
}

bool improv_code_given(bool owned, bool online, bool accepted, uint32_t now, uint32_t code_end)
{
    return !owned && online && accepted && (int32_t)(code_end - now) > 0;
}

improv_url_step_t improv_url_step(const improv_url_in_t *in)
{
    if (in->online && in->has_code && in->accepted) {
        return IMPROV_URL_ANSWER; /* the cloud has it: the link pairs at once */
    }
    if (in->online && !in->has_code && in->since_online_ms >= IMPROV_ONLINE_GRACE_MS) {
        return IMPROV_URL_ANSWER; /* none is coming: an owner, or the app did not ask (an empty list) */
    }
    if (in->asked_here) {
        return in->has_code || in->since_pending_ms >= IMPROV_CODE_WAIT_MS ? IMPROV_URL_ANSWER : IMPROV_URL_WAIT;
    }
    if (in->since_pending_ms < IMPROV_URL_WAIT_MS) {
        return IMPROV_URL_WAIT;
    }
    if (in->online) { /* with no code, the grace above answers */
        return in->has_code && in->since_online_ms >= IMPROV_ACCEPT_WAIT_MS ? IMPROV_URL_ANSWER : IMPROV_URL_WAIT;
    }
    return in->has_code ? IMPROV_URL_ANSWER : IMPROV_URL_ASK;
}

improv_auth_t improv_ble_wifi_auth(bool in_window, improv_owner_t owner)
{
    if (in_window || owner == IMPROV_OWNER_NONE) {
        return IMPROV_AUTH_ALLOW;
    }
    return owner == IMPROV_OWNER_OWNED ? IMPROV_AUTH_REFUSE : IMPROV_AUTH_ASK;
}

improv_no_url_t improv_no_url(improv_owner_t owner, bool has_code)
{
    if (owner == IMPROV_OWNER_OWNED) {
        return IMPROV_NO_URL_OWNED;
    }
    return has_code ? IMPROV_NO_URL_NO_BASE : IMPROV_NO_URL_NO_CODE;
}

const char *improv_no_url_text(improv_no_url_t why)
{
    switch (why) {
    case IMPROV_NO_URL_OWNED:
        return "(a placa já tem dono)";
    case IMPROV_NO_URL_NO_CODE:
        return "(sem código de pareamento)";
    case IMPROV_NO_URL_NO_BASE:
        break;
    }
    return "(sem a base de pareamento da nuvem)";
}

improv_ble_fate_t improv_ble_fate(bool in_window, improv_owner_t owner)
{
    if (in_window || owner == IMPROV_OWNER_NONE) {
        return IMPROV_BLE_KEEP;
    }
    return owner == IMPROV_OWNER_OWNED ? IMPROV_BLE_OFF : IMPROV_BLE_ASK;
}
