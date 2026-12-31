/* F1 T2.9: the public API of scope §6.3, as it freezes at the end of the F1, checked at compile time against devui.h
 * (with the stubs of tests/api/stub for the ESP-IDF's headers). Compiling is the test: each of the twelve functions
 * with its exact type (with -Werror and /WX, a different signature fails), the fields of devui_config_t the scope
 * names (bundle_sig, the provisioning token and the options included), every event with the reserved OWNER_CHANGED,
 * the flags with their wire bits (spec §3.1) and the SDK's errors. tests/CMakeLists.txt builds it; the header of
 * 13/10 (git show d25f115:ports/esp-idf/devui/include/devui.h) fails it. */

#include "devui.h"

/* the twelve functions (scope §6.3) */
devui_err_t (*const api_start)(const devui_config_t *cfg) = devui_start;
devui_err_t (*const api_stop)(void) = devui_stop;
void (*const api_on_message)(void (*cb)(const devui_msg_t *m, void *ctx), void *ctx) = devui_on_message;
void (*const api_on_event)(void (*cb)(const devui_event_t *ev, void *ctx), void *ctx) = devui_on_event;
devui_err_t (*const api_send)(uint16_t session, const void *data, size_t len, uint32_t flags) = devui_send;
devui_err_t (*const api_reply)(const devui_msg_t *req, const void *data, size_t len) = devui_reply;
devui_err_t (*const api_reply_read_only)(const devui_msg_t *req, const void *data, size_t len) =
    devui_reply_read_only; /* P91, an addition (spec §3.1) */
devui_err_t (*const api_session_info)(uint16_t session, devui_session_info_t *out) = devui_session_info;
devui_status_t (*const api_status)(void) = devui_status;
devui_err_t (*const api_pair_begin)(void) = devui_pair_begin;
devui_err_t (*const api_pair_confirm)(void) = devui_pair_confirm;
devui_err_t (*const api_factory_reset)(void) = devui_factory_reset;
devui_err_t (*const api_local)(void) = devui_local;
devui_err_t (*const api_trust_order_local)(const uint8_t *order, size_t len) = devui_trust_order_local;
devui_err_t (*const api_audit)(const char *text) = devui_audit; /* F3 T2.1, an addition (spec §13c) */
/* the phone's resources (P96): additions */
devui_err_t (*const api_notify)(const char *text, uint8_t kind, uint8_t level, const char *route) = devui_notify;
devui_err_t (*const api_alarms_set)(uint16_t n, const char *tag, bool (*alarm)(uint16_t i, devui_alarm_t *out, void *ctx),
                                    void (*cb)(const devui_alarms_result_t *r, void *ctx), void *ctx) = devui_alarms_set;
devui_err_t (*const api_alarms_get)(void (*cb)(const devui_alarms_result_t *r, void *ctx), void *ctx) = devui_alarms_get;
devui_err_t (*const api_session_close)(uint16_t session, uint16_t reason) = devui_session_close; /* F3 B18, B9 */
devui_err_t (*const api_call)(const char *alias, const void *data, size_t len, uint32_t timeout_ms,
                              void (*cb)(const devui_call_result_t *r, void *ctx), void *ctx) = devui_call; /* F3 B18,
                                                                                                             * D6 */
/* the requests through the cloud (spec §13o): an addition */
devui_err_t (*const api_fetch)(const devui_fetch_request_t *req, void (*cb)(const devui_fetch_event_t *e, void *ctx),
                               void *ctx) = devui_fetch;
devui_err_t (*const api_fetch_get)(const char *url, const uint8_t *tag, uint32_t max,
                                   void (*cb)(const devui_fetch_event_t *e, void *ctx), void *ctx) = devui_fetch_get;
/* the simple database (P82, T17.3): additions */
devui_err_t (*const api_db_request)(uint8_t scope, const char *op, const char *table, const char *query,
                                    void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx) = devui_db_request;
devui_err_t (*const api_db_insert)(uint8_t scope, const char *table, const char *record,
                                   void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx) = devui_db_insert;
devui_err_t (*const api_db_update)(uint8_t scope, const char *table, const char *id, const char *set,
                                   void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx) = devui_db_update;
devui_err_t (*const api_db_delete)(uint8_t scope, const char *table, const char *id,
                                   void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx) = devui_db_delete;
devui_err_t (*const api_db_find)(uint8_t scope, const char *table, const char *query,
                                 void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx) = devui_db_find;
devui_err_t (*const api_db_aggregate)(uint8_t scope, const char *table, const char *query,
                                      void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx) = devui_db_aggregate;
devui_err_t (*const api_db_queue)(uint8_t where, uint16_t max_records, size_t max_bytes) = devui_db_queue;

/* the binary contract of the screen and the history (P95): additions */
devui_err_t (*const api_publish)(const devui_contract_t *contract, const void *state) = devui_publish;
int64_t (*const api_time_ms)(void) = devui_time_ms;
devui_err_t (*const api_history_status)(devui_history_status_t *out) = devui_history_status;
devui_err_t (*const api_history_flush)(uint32_t timeout_ms) = devui_history_flush;
devui_err_t (*const api_history_give)(uint32_t id, const void *records, size_t len, size_t *used) = devui_history_give;

/* A compile-time check, C99: a negative array size is an error. */
#define API_ASSERT(name, cond) typedef char api_assert_##name[(cond) ? 1 : -1]

/* the flags are the bits of the frame (spec §3.1) */
API_ASSERT(text, DEVUI_TEXT == 0x04u);
API_ASSERT(ack_req, DEVUI_ACK_REQ == 0x02u);
API_ASSERT(state, DEVUI_STATE == 0x10u);
API_ASSERT(request, DEVUI_REQUEST == 0x20u);
API_ASSERT(all, DEVUI_ALL == 0u);
API_ASSERT(audit_max, DEVUI_AUDIT_MAX == 128u); /* the AUDIT_TEXT's ceiling (spec §13c) */
API_ASSERT(notify, DEVUI_NOTIFY_MAX == 120u && DEVUI_NOTICE == 0u && DEVUI_ALERT == 1u); /* the wire's (P96) */
API_ASSERT(reader_data, DEVUI_OPT_READER_DATA == 0x01u);
API_ASSERT(owner_event, DEVUI_OPT_OWNER_EVENT == 0x02u); /* bit 1 of OPTIONS (F2, spec §13b.1, DP22) */
/* the kinds of a session are the SESSION_KIND of the wire (spec §7.1): a browser's tab, a call of the API (F3 B18) */
API_ASSERT(session_kinds, DEVUI_SESSION_BROWSER == 0u && DEVUI_SESSION_API == 2u);
/* the SDK's errors keep their values: firmware in the field compares against them */
API_ASSERT(over_quota, DEVUI_ERR_OVER_QUOTA == 0x7D01);
API_ASSERT(has_owner, DEVUI_ERR_HAS_OWNER == 0x7D02);
API_ASSERT(stale_request, DEVUI_ERR_STALE_REQUEST == 0x7D03); /* devui_reply to an ended connection (F1 T3.5) */
API_ASSERT(db_limit, DEVUI_ERR_DB_LIMIT == 0x7D04); /* 4 requests to the database wait (P82, T17.3) */
/* the database's scopes and answers are the wire's (spec §13k.2, §13k.4) */
API_ASSERT(db_scopes, DEVUI_DB_DEVICE == 0u && DEVUI_DB_ACCOUNT == 1u);
API_ASSERT(db_status, DEVUI_DB_OK == 0u && DEVUI_DB_INVALID == 1u && DEVUI_DB_FORBIDDEN == 2u &&
                          DEVUI_DB_NOT_FOUND == 3u && DEVUI_DB_QUOTA == 4u && DEVUI_DB_LIMIT == 5u &&
                          DEVUI_DB_UNAVAILABLE == 6u && DEVUI_DB_TOO_LARGE == 7u && DEVUI_DB_ERROR == 0xFFu);
API_ASSERT(db_queue, DEVUI_DB_QUEUE_OFF == 0u && DEVUI_DB_QUEUE_RAM == 1u && DEVUI_DB_QUEUE_FLASH == 2u);
/* the events keep their values; OWNER_CHANGED, reserved at the end in the F1 (D21), is emitted from the 1.2 (F2) */
API_ASSERT(ev_online, DEVUI_EV_ONLINE == 0);
API_ASSERT(ev_update, DEVUI_EV_UPDATE_ADVISED == 13);
API_ASSERT(ev_owner, DEVUI_EV_OWNER_CHANGED == 14);
API_ASSERT(ev_trust, DEVUI_EV_TRUST_ORDER == 15); /* the trust orders (F2 T10.3), added at the end */
API_ASSERT(ev_accepted, DEVUI_EV_PAIR_CODE_ACCEPTED == 16); /* the code valid in the cloud (F2 ble-pos), at the end */
API_ASSERT(ev_history, DEVUI_EV_PREFS == 17 && DEVUI_EV_HISTORY_SAMPLE == 18 && DEVUI_EV_HISTORY_WANT == 19 &&
                           DEVUI_EV_HISTORY_STORED == 20); /* the contract's history (P95), at the end */
API_ASSERT(ev_phone, DEVUI_EV_PHONE == 21 && DEVUI_OPT_PHONE == 0x800u); /* bit 11 of OPTIONS (P96) */
API_ASSERT(phone_kinds, DEVUI_PHONE_ALARM_RANG == 1u && DEVUI_PHONE_ALARM_STOPPED == 2u &&
                            DEVUI_PHONE_ALARM_SNOOZED == 3u && DEVUI_PHONE_ALERT_STOPPED == 4u &&
                            DEVUI_PHONE_HELP_ASKED == 5u && DEVUI_PHONE_HELP_ENDED == 6u);
API_ASSERT(history_state, DEVUI_HISTORY_OFFLINE == 0u && DEVUI_HISTORY_WAITING == 1u && DEVUI_HISTORY_ON == 2u);
API_ASSERT(history_record, DEVUI_HISTORY_RECORD_HEADER == DEVUI_CONTRACT_RECORD_HEADER);
API_ASSERT(order_ev, DEVUI_ORDER_APPLIED == 1u && DEVUI_ORDER_PENDING == 2u && DEVUI_ORDER_REFUSED == 3u &&
                         DEVUI_ORDER_DUE == 4u && DEVUI_ORDER_CONFIRMED == 5u && DEVUI_ORDER_RETURNED == 6u);
API_ASSERT(order_seq32, sizeof(((const devui_event_t *)0)->order_seq) == 4); /* SEQ is a u32 (§13b.6) */
API_ASSERT(status, DEVUI_STATUS_STOPPED == 0 && DEVUI_STATUS_ONLINE == 2);
/* the reasons of OFFLINE keep their values (F1 T3.4): an app's portrait or log compares against them */
API_ASSERT(off_unknown, DEVUI_OFFLINE_UNKNOWN == 0);
API_ASSERT(off_network, DEVUI_OFFLINE_NETWORK == 1);
API_ASSERT(off_cloud, DEVUI_OFFLINE_CLOUD == 2);
API_ASSERT(off_device, DEVUI_OFFLINE_DEVICE == 3);
API_ASSERT(off_silent, DEVUI_OFFLINE_SILENT == 4);
API_ASSERT(off_send, DEVUI_OFFLINE_SEND_STALLED == 5);
API_ASSERT(off_stopped, DEVUI_OFFLINE_STOPPED == 6);
API_ASSERT(close_code16, sizeof(((const devui_event_t *)0)->close_code) == 2);
API_ASSERT(owner_gen32, sizeof(((const devui_event_t *)0)->owner_gen) == 4); /* OWNER_GEN is a u32 (§13b.1) */

/* every field the scope names, with its type */
devui_config_t api_config(void);
devui_config_t api_config(void)
{
    devui_config_t c = DEVUI_CONFIG_DEFAULT();
    const uint8_t *bundle = c.bundle;
    const uint8_t *sig = c.bundle_sig;
    size_t sizes = c.bundle_size + c.manifest_size + c.bundle_sig_size;
    const char *texts[4];
    void (*hold)(bool hold, void *ctx) = c.adc_hold;
    texts[0] = c.project_key;
    texts[1] = c.fw_version;
    texts[2] = c.provision_token;
    texts[3] = c.host;
    c.options = DEVUI_OPT_READER_DATA;
    c.adc_hold = hold;
    c.adc_ctx = (void *)texts;
    c.task_wdt = bundle == sig && sizes == 0;
    c.port = 443;
    c.ca_pem = c.manifest != NULL ? texts[3] : NULL;
    return c;
}

/* the message and the event carry what the scope says */
size_t api_event(const devui_event_t *ev, const devui_msg_t *m);
size_t api_event(const devui_event_t *ev, const devui_msg_t *m)
{
    devui_session_info_t info = {.open = true, .role = 1};
    const uint8_t *user = ev->user; /* SESSION_OPEN: the pseudonym (Q5) */
    const uint16_t *close_code = &ev->close_code; /* OFFLINE: the close code, 16 bits (F1 T3.4) */
    size_t n = (size_t)ev->session + ev->role + ev->reopened + ev->result + ev->pair_ttl_s + info.open + info.role;
    n += (size_t)(ev->pair_code != NULL) + (size_t)(ev->pair_url != NULL) + (size_t)(user != NULL);
    n += (size_t)*close_code;
    n += (size_t)ev->owner_gen; /* OWNER_CHANGED: the generation of the new ownership (F2 T6.2) */
    n += (size_t)ev->order_event + ev->order_kind + ev->order_reason + ev->order_seq; /* TRUST_ORDER (F2 T10.3) */
    n += (size_t)ev->session_kind + info.kind; /* SESSION_OPEN, devui_session_info: a tab or the API (F3 B18) */
    n += (size_t)m->session + m->id + m->flags + m->len + (size_t)(m->data != NULL);
    n += (size_t)m->conn; /* the connection the request came on: devui_reply checks it (F1 T3.5) */
    return n;
}
