#ifndef DEVUI_PROTO_H
#define DEVUI_PROTO_H

/* devui.1 wire format: frame header, TLVs and the registry of types, flags and codes.
 * The spec lives in thingface-hub/docs/protocol/devui-1.md; section numbers below refer to it. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "devui/devui_config.h" /* the build's knobs, before every default of the core */

#ifdef __cplusplus
extern "C" {
#endif

#define DEVUI_HDR_SIZE 8u
/* What one DATA frame costs in a session's credit window, at least (P29): the window also bounds the frames in
 * flight, so the port can size its input queue by it. */
#define DEVUI_MIN_FRAME_COST 64u

/* Frame types (§5). Types not listed here are unknown or reserved (0x61-0x62, D21) and are ignored on receive, and so
 * are the browser leg's (0x70-0x74, §12.1). */
#define DEVUI_T_CHALLENGE 0x01u
#define DEVUI_T_HELLO 0x02u
#define DEVUI_T_HELLO_ACK 0x03u
#define DEVUI_T_SESSION_OPEN 0x10u
#define DEVUI_T_SESSION_CLOSE 0x11u
#define DEVUI_T_DATA 0x20u
#define DEVUI_T_ACK 0x21u
#define DEVUI_T_CREDIT 0x22u
#define DEVUI_T_CLOCK 0x23u /* the gateway's clock, between DATA frames going down (P30) */
/* F3 B18 stage 4 (§13f, P73): a call of one device to another by the alias of a link, and its result. Both are origin
 * frames of session 0, in pieces with MORE as the TRUST_ORDER, in a row: CALL goes up (from the cloud: 4400), with
 * CALL_ALIAS, CALL_FLAGS, CALL_TIMEOUT_MS and CALL_DATA; CALL_REPLY comes down (from the device: 4400), with CALL_ID,
 * CALL_RESULT, CALL_FLAGS, CALL_DATA and RETRY_AFTER_MS. */
#define DEVUI_T_CALL 0x24u
#define DEVUI_T_CALL_REPLY 0x25u
/* The reassembled payload of a CALL, at most: the 4,096 B of CALL_DATA and the other TLVs (§13f.1). A CALL_REPLY's is
 * the receiver's MAX_RX_MSG plus DEVUI_CALL_REPLY_EXTRA. */
#define DEVUI_CALL_PAYLOAD_MAX 4160u
#define DEVUI_CALL_REPLY_EXTRA 64u
#define DEVUI_CALL_DATA_MAX 4096u
#define DEVUI_CALL_ALIAS_MAX 32u
#define DEVUI_CALL_TIMEOUT_MAX_MS 10000u /* also the default, for a CALL_TIMEOUT_MS absent or 0 */
/* The simple database of the owner account (T15.2, spec §13k, P82): the device's request and the cloud's reply, frames
 * of session 0, in pieces with MORE as the CALL: DB goes up (from the cloud: 4400), with DB_QUERY (the request in JSON);
 * DB_REPLY comes down (from the device: 4400), with DB_ID, DB_RESULT, DB_ANSWER (the answer in JSON) and RETRY_AFTER_MS.
 * The reassembled payload of a DB is at most DEVUI_DB_PAYLOAD_MAX; a DB_REPLY's, the MAX_RX_MSG plus
 * DEVUI_CALL_REPLY_EXTRA. The wire never checks the JSON. */
#define DEVUI_T_DB 0x26u
#define DEVUI_T_DB_REPLY 0x27u
#define DEVUI_DB_PAYLOAD_MAX 4160u
#define DEVUI_DB_QUERY_MAX 4096u
/* The requests through the cloud (spec §13o; the hub's proposal 2026-12-19): FETCH goes up (from the cloud: 4400), in
 * pieces with MORE, the reassembled payload at most DEVUI_FETCH_PAYLOAD_MAX; FETCH_REPLY comes down, in pieces when it
 * does not fit a frame, at most the MAX_RX_MSG plus DEVUI_CALL_REPLY_EXTRA; FETCH_CHUNK comes down with no TLV (fetch
 * id u32, offset u32, bytes), and FETCH_WANT goes up with the body's credit. The cloud announces it with FETCH_QUOTA
 * in the HELLO_ACK: without it, the device never sends a FETCH. */
#define DEVUI_T_FETCH 0x28u
#define DEVUI_T_FETCH_REPLY 0x29u
#define DEVUI_T_FETCH_CHUNK 0x2Au
#define DEVUI_T_FETCH_WANT 0x2Bu
#define DEVUI_T_RTC 0x2Cu /* the direct channel (§13p, P90): known only to a build with DEVUI_DIRECT, the computer's */
/* The binary contract of the screen and the history (contrato-1.md, P95; devui_contract.h), frames of session 0, only
 * after the HELLO_ACK and only for a device whose HELLO set bit 10 of OPTIONS (DEVUI_OPT_CONTRACT); to any other the
 * three are unknown types. PUBLISH goes up (from the cloud: 4400), one whole message of the contract with no TLV, in one
 * frame, with no uplink credit; PUBLISH_ACK comes down (from the device: 4400), with HISTORY_ACK and RETRY_AFTER_MS;
 * CONTRACT goes both ways: up with CONTRACT_ID, HISTORY_BASE, HISTORY_LIMITS and CONTRACT_FORMAT, down with CONTRACT_RESULT,
 * CONTRACT_RATES, WATCH, WANT_WHOLE and WANT_ACTIONS, only what changed. */
#define DEVUI_T_PUBLISH 0x2Du
#define DEVUI_T_PUBLISH_ACK 0x2Eu
#define DEVUI_T_CONTRACT 0x2Fu
#define DEVUI_FETCH_PAYLOAD_MAX 8192u
#define DEVUI_FETCH_URL_MIN 9u
#define DEVUI_FETCH_URL_MAX 1024u
#define DEVUI_FETCH_BODY_MAX 4096u
#define DEVUI_FETCH_HEADERS_N 4u
#define DEVUI_FETCH_HEADER_NAME_MAX 64u
#define DEVUI_FETCH_HEADER_VALUE_MAX 512u
#define DEVUI_FETCH_HEADERS_MAX (1u + DEVUI_FETCH_HEADERS_N * (1u + DEVUI_FETCH_HEADER_NAME_MAX + 2u + DEVUI_FETCH_HEADER_VALUE_MAX))
#define DEVUI_FETCH_TYPE_MAX 64u
#define DEVUI_FETCH_LOCATION_MAX 1024u
#define DEVUI_FETCH_CHUNK_MIN 9u
#define DEVUI_T_BUNDLE_WANT 0x30u
#define DEVUI_T_BUNDLE_CHUNK 0x31u
#define DEVUI_T_BUNDLE_DONE 0x32u
/* The firmware update (T37.2 of the OTA, spec §13m, P87; devui_fw.h), frames of session 0, only after the HELLO_ACK:
 * FW_OFFER comes down (from the device: 4400), in pieces with MORE as the DB_REPLY, with the TLVs of §13m.2, up to the
 * MAX_RX_MSG; FW_STATUS goes up (from the cloud: 4400), what the board did (§13m.3); FW_WANT goes up, the request of
 * the channel mode (§13m.4); FW_CHUNK comes down, the artifact's bytes with no TLV (release u32 || offset u32 ||
 * bytes), checked by the window of the last FW_WANT the board sent on this connection (devui_rx_fw_want). */
#define DEVUI_T_FW_OFFER 0x33u
#define DEVUI_T_FW_STATUS 0x34u
#define DEVUI_T_FW_WANT 0x35u
#define DEVUI_T_FW_CHUNK 0x36u
#define DEVUI_T_PAIR 0x40u   /* F1, 1.1 (§6.4): the operation goes in PAIR_OP */
#define DEVUI_T_UNPAIR 0x41u /* F1, 1.1: device to cloud, no answer; the SIGNATURE since F3 T4.13 (P75) */
#define DEVUI_T_PARAMS 0x50u
#define DEVUI_T_GOAWAY 0x51u
/* F3 T2.1 (§13c, P64): a business event of the firmware, device to cloud, session 0, with AUDIT_TEXT and
 * AUDIT_DEVICE_MS; the cloud keeps it with its own time and who was in session. From the cloud: 4400. */
#define DEVUI_T_AUDIT 0x60u
/* The phone's resources (recursos-1.md §2, P96): a notice or an alert for the phones of who allowed it, device to cloud,
 * session 0, with NOTIFY_TEXT, NOTIFY_KIND, NOTIFY_LEVEL and NOTIFY_ROUTE: a text or a kind at least. From the cloud:
 * 4400. */
#define DEVUI_T_NOTIFY 0x62u
#define DEVUI_T_OWNER_CHANGED 0x63u /* F2, 1.2 (§13b.1): cloud to device, session 0, with OWNER_GEN */
#define DEVUI_T_TRUST_ORDER 0x64u   /* F2, 1.2 (§13b.2): cloud to device, session 0, ORDER_OBJECT, in pieces with MORE */
/* F3 T4.10 (§13c.8, P72 A1): cloud to device, session 0, after the HELLO_ACK: the cloud's next owner key, with
 * OWNER_KEY_POINT, OWNER_KEY_SEQ and the OWNER_SIG of an owner key the device has (devui_owner.h) */
#define DEVUI_T_OWNER_KEY 0x65u
/* The account's preferences (T20.1 of the time zone, spec §13l, P83): cloud to device, session 0, an origin frame, only
 * after the HELLO_ACK and only to a device whose HELLO set bit 7 of OPTIONS (DEVUI_OPT_PREFS), with TIME_ZONE, POSIX_TZ
 * and LOCALE, the three required, once each (devui_prefs_parse). From the device: 4400; in the limbo, the device answers
 * 4400 and changes nothing. */
#define DEVUI_T_PREFS 0x66u
/* What happened on a phone (recursos-1.md §4, P96): cloud to device, session 0, only to a device whose HELLO set bit 11 of
 * OPTIONS (DEVUI_OPT_PHONE), with PHONE_KIND, PHONE_REF, PHONE_AT_MS and USER_PSEUDONYM; only the first is required. From
 * the device: 4400. */
#define DEVUI_T_PHONE_EVENT 0x67u
/* The reassembled payload of a TRUST_ORDER, at most (§13b.2, P55): the receiver's ceiling is the lower of this and its
 * MAX_RX_MSG, however large that one is. */
#define DEVUI_TRUST_ORDER_MAX 4096u
#define DEVUI_T_ERROR 0x7Fu

/* Flags (§3.1). Only DATA uses them. */
#define DEVUI_F_MORE 0x01u
#define DEVUI_F_ACK_REQ 0x02u
#define DEVUI_F_TEXT 0x04u
#define DEVUI_F_E2E 0x08u
#define DEVUI_F_STATE 0x10u
#define DEVUI_F_REQUEST 0x20u
#define DEVUI_F_REPLY 0x40u
#define DEVUI_F_READ_ONLY 0x80u /* P91: with REPLY only, device to cloud: this answer did nothing. The receiver here
                                 * ignores it (it is not in DEVUI_F_DEFINED), as every receiver before the P91 does */
#define DEVUI_F_DEFINED 0x7Fu

/* Sessions (§3.2) */
#define DEVUI_SESSION_CONN 0x0000u
#define DEVUI_SESSION_CLOUD_MAX 0x7FFFu
#define DEVUI_SESSION_LOCAL_MIN 0x8000u
#define DEVUI_SESSION_INVALID 0xFFFFu

/* TLV types (§4.1) */
#define DEVUI_TLV_NONCE 0x01u
#define DEVUI_TLV_CONN_ID 0x02u
#define DEVUI_TLV_SERVER_TIME_MS 0x03u
#define DEVUI_TLV_PUBKEY 0x04u
#define DEVUI_TLV_SIGNATURE 0x05u
#define DEVUI_TLV_PREV_CONN_ID 0x06u
#define DEVUI_TLV_PROJECT_KEY 0x07u
#define DEVUI_TLV_PROVISION_TOKEN 0x08u /* text up to 128 B: the account's provisioning token, a secret (F3, §13c.6) */
/* The longest PROVISION_TOKEN (spec §4.1, P67) */
#define DEVUI_PROVISION_TOKEN_MAX 128u
#define DEVUI_TLV_PROTO_VERSION 0x10u
#define DEVUI_TLV_SDK_VERSION 0x11u
#define DEVUI_TLV_FW_VERSION 0x12u
#define DEVUI_TLV_PLATFORM_VERSION 0x13u
#define DEVUI_TLV_CHIP 0x14u
#define DEVUI_TLV_CHIP_REV 0x15u
/* Where the identity key lives (F3 T5.5, spec §13c.10, P76): 2 B in the HELLO, the scheme (u8) then the signals (u8,
 * bits). The SDK with the P76 sends it in every HELLO but the 1.0 mode's; the cloud computes the key's level from it
 * (the table is the cloud's, so it changes with no new firmware) and refuses the pairing below a product's minimum
 * (PAIR_RESULT 4). Self-declared: the HELLO's signature proves the key, not where it lives. */
#define DEVUI_TLV_KEY_STORE 0x16u
#define DEVUI_KEY_STORE_NVS 1u               /* the key in a plain NVS (or the ESP8266's sector, the POSIX file) */
#define DEVUI_KEY_STORE_NVS_ENC 2u           /* the key in the NVS encrypted by the IDF's NVS encryption */
#define DEVUI_KEY_STORE_FACTORY_FLASH_ENC 3u /* factory identity: NVS devui_id under the flash encryption (ESP32) */
#define DEVUI_KEY_STORE_FACTORY_HMAC 4u      /* factory identity: NVS devui_id keyed by the eFuse's HMAC key */
#define DEVUI_KEY_STORE_FACTORY_ECDSA 5u     /* factory identity: the key in the eFuse, the ECDSA peripheral signs */
#define DEVUI_KEY_SIG_FLASH_ENC 0x01u        /* the flash encryption is on */
#define DEVUI_KEY_SIG_SECURE_BOOT 0x02u      /* the secure boot is on */
#define DEVUI_KEY_SIG_EFUSE_VIRTUAL 0x04u    /* the eFuse is the IDF's virtual one (the test setup): protects nothing */
#define DEVUI_TLV_MAX_RX_FRAME 0x20u
#define DEVUI_TLV_MAX_RX_MSG 0x21u
#define DEVUI_TLV_SESSION_WINDOW 0x22u
#define DEVUI_TLV_MAX_TX_MSG 0x23u
#define DEVUI_TLV_MAX_SESSIONS 0x24u
#define DEVUI_TLV_OPTIONS 0x25u
/* OPTIONS bits the SDK sets by itself (the app's are devui.h's DEVUI_OPT_*): bit 2, the device serves API sessions
 * (SESSION_KIND 2; F3 B18, decision A12 of 26/10: always, in every HELLO but the 1.0 mode's). The cloud opens an API
 * session only on a connection whose HELLO had it, and answers the caller 422 no_api otherwise. */
#define DEVUI_OPT_API_SESSIONS 0x04u
/* Bit 3: the device serves the session of another device (SESSION_KIND 3; F3 B18 stage 4, §13f.3, P73, decision D2 of
 * 27/10: always, as bit 2). The cloud opens it only on a connection whose HELLO had it, and answers the caller
 * unsupported otherwise. */
#define DEVUI_OPT_DEVICE_SESSIONS 0x08u
/* Bit 4, UNPAIR_SIGNED: the device signs its UNPAIR (F3 T4.13, P75, §6.4): the SIGNATURE (0x05, 64 B) over
 * SHA-256("devui.1/unpair\0" || device_id), with the identity key of the HELLO's. Always, as bits 2 and 3 (no option
 * turns it off), but not in the 1.0 mode, which sends no UNPAIR. The cloud's api locks the device's record at the first
 * HELLO with it, and from then on refuses an UNPAIR without a signature that verifies. */
#define DEVUI_OPT_UNPAIR_SIGNED 0x10u
/* Bit 6, VAULT (F3 T8.2, P79, spec §13i): the device is in the vault mode, and its browser sessions trade only DATA with
 * E2E (the vault's envelope, devui_vault.h). Set by the SDK when the config asks for the mode; bits 2 and 3 are then
 * left out (API and device sessions bring clear text from the cloud by nature). Bit 5 stays free (P78). */
#define DEVUI_OPT_VAULT 0x40u
/* Bit 7, PREFS (T20.1 of the time zone, P83, spec §13l.1): the SDK handles the PREFS frame. Always, as bits 2 to 4 (the
 * vault mode included: the preferences are no clear text of a tab), but not in the 1.0 mode. The cloud sends PREFS only
 * on a connection whose HELLO had it. */
#define DEVUI_OPT_PREFS 0x80u
/* Bit 8, FORGET_WIFI (P88, spec §13c.8, B2): the device forgets its stored network when the end of the ownership asks
 * (UNOWN_WIFI). Set by the port when the module of the network from a phone runs (devui_wifi), never by the app; with
 * it the 4410 is only a notice on a device with no owner keys too: the limbo comes with the next HELLO_ACK, which
 * carries the request. */
#define DEVUI_OPT_FORGET_WIFI 0x100u
/* Bit 9, DIRECT (P90, spec §13p): the device opens direct channels with the pages. Set by the port, never by the app. */
#define DEVUI_OPT_DIRECT 0x200u
/* Bit 10, CONTRACT (P95, contrato-1.md §4): the firmware uses a contract, and the SDK speaks PUBLISH and CONTRACT. Set by
 * the core when a contract is in use on the connection (devui_conn_contract.h), never in the vault mode. */
#define DEVUI_OPT_CONTRACT 0x400u
/* Bit 11, PHONE (P96, recursos-1.md §4): the app takes the PHONE_EVENT. The app's to set (devui.h's option of the same
 * name); the core delivers the frame only with it, and leaves it out in the 1.0 mode. */
#define DEVUI_OPT_PHONE 0x800u
#define DEVUI_TLV_ORDER_SEQ 0x26u /* u32 in the HELLO: the highest SEQ of a trust order accepted (F2, 1.2, §13b.6, P59) */
/* u32 (F3 T4.10, §13c.8, P72): in the HELLO of a device with the build's owner keys, the highest OWNER_KEY sequence it
 * accepted (0: none); in OWNER_KEY, the sequence of the key it brings */
#define DEVUI_TLV_OWNER_KEY_SEQ 0x27u
#define DEVUI_TLV_BUNDLE_HASH 0x30u
#define DEVUI_TLV_BUNDLE_SIZE 0x31u
#define DEVUI_TLV_MANIFEST_HASH 0x32u
/* The bundle's signature in the HELLO (F3 T4.2, spec §13c.3 and §13c.4, P65): 72 B, the fingerprint of the maker's key
 * (8 B) and the Ed25519 signature (64 B) of "devui.1/bundle\0" || BUNDLE_HASH || MANIFEST_HASH, written by the packer
 * (devui_pack.py --sign-key); the SDK sends it as the build wrote it and never checks it. */
#define DEVUI_TLV_BUNDLE_SIG 0x33u
#define DEVUI_BUNDLE_SIG_LEN 72u
#define DEVUI_TLV_BUNDLE_STATUS 0x34u
#define DEVUI_TLV_OFFSET 0x35u
#define DEVUI_TLV_RESULT 0x36u
/* RESULT values of the BUNDLE_DONE (spec §4.1, §9): 0 accepted, 1 different hash, 2 too large, 3 invalid container,
 * 4 REJECT (P50); 5 try later (T0.11 of the migration, spec §13j, P81): the container was right but the cloud's store
 * failed to keep it; the BUNDLE_DONE may carry RETRY_AFTER_MS. */
#define DEVUI_BUNDLE_RESULT_RETRY 5u
#define DEVUI_TLV_BOOT_ID 0x40u
#define DEVUI_TLV_RESET_REASON 0x41u
#define DEVUI_TLV_RECONNECTS 0x42u
#define DEVUI_TLV_HEAP_MIN 0x43u
#define DEVUI_TLV_STACK_SLACK 0x44u
#define DEVUI_TLV_PAIR_OP 0x45u
#define DEVUI_TLV_PAIR_CODE 0x46u /* 8 B: ASCII of Crockford base32, upper case, no hyphen */
#define DEVUI_TLV_PAIR_TTL_S 0x47u
#define DEVUI_TLV_PAIR_PRESSES 0x48u
#define DEVUI_TLV_PAIR_RESULT 0x49u
/* PAIR_RESULT values (spec §6.4): 0 paired, 1 code expired or unknown, 2 button refused, 3 the plan's ceiling, 4 the
 * key's protection below the product's minimum (F3 T5.5, §13c.10, P76); the device stays in the limbo but for 0 */
#define DEVUI_PAIR_RESULT_KEY_LEVEL 4u
/* The diagnosis of a drop in the HELLO (spec §6.2.1, P61; 21/10): why the last connection that reached the HELLO_ACK
 * ended, 3 B (reason u8, a devui_offline_reason_t of the port's devui.h, 0 = none since boot; close code u16), and the
 * Wi-Fi's RSSI at the HELLO, i8 in dBm. */
#define DEVUI_TLV_LAST_DROP 0x4Bu
#define DEVUI_TLV_WIFI_RSSI 0x4Cu
/* Reserved TLV, with no size rule, so the receiver ignores it: PAIR_E2E 0x4A (D15, F3). */
#define DEVUI_TLV_OWNED 0x50u
#define DEVUI_TLV_PING_INTERVAL_S 0x51u
#define DEVUI_TLV_PONG_TIMEOUT_S 0x52u
#define DEVUI_TLV_BACKOFF_CEIL_MS 0x53u
#define DEVUI_TLV_RECONNECT_WINDOW_MS 0x54u
#define DEVUI_TLV_UPLINK_WINDOW 0x55u
#define DEVUI_TLV_MAX_TX_FRAME 0x56u
#define DEVUI_TLV_QUOTA_MSGS_PER_S 0x57u
#define DEVUI_TLV_QUOTA_BYTES_PER_S 0x58u
#define DEVUI_TLV_EFFECTIVE_SESSIONS 0x59u
#define DEVUI_TLV_UPDATE_ADVISED 0x5Au
#define DEVUI_TLV_PAIR_BASE_URL 0x5Bu /* text up to 128 B, HELLO_ACK to a 1.1 device (Q16) */
/* u8 in the HELLO_ACK, next to BUNDLE_STATUS REJECT (F3 T4.2, spec §13c.4, P65): why the cloud refuses the bundle the
 * HELLO announced. A value the SDK does not know is only logged. */
#define DEVUI_TLV_REFUSAL 0x5Cu
#define DEVUI_REFUSAL_LOCKED 1u        /* the product is locked: not one of its signed publications (F3 T4.3) */
#define DEVUI_REFUSAL_BAD_SIGNATURE 2u /* the BUNDLE_SIG does not verify with an active key of the product */
#define DEVUI_REFUSAL_ROLLBACK 3u      /* a signed publication below the product's security version (F3 T4.4) */
#define DEVUI_REFUSAL_CLOUD_UI 4u      /* the product serves its UI from the cloud: no bundle of the board is used (P84) */
#define DEVUI_TLV_OWNER_SIG 0x5Fu     /* 72 B, F3 T4.6 (§13c.7): the owner key's fingerprint and r || s; HELLO_ACK and
                                       * OWNER_CHANGED (devui_owner.h) */
#define DEVUI_TLV_OWNER_GEN 0x5Du     /* u32, never 0: the generation of the ownership; HELLO_ACK and OWNER_CHANGED
                                       * (F2, 1.2, §13b.1) */
#define DEVUI_TLV_QUOTA_KIND 0x5Eu    /* u8, in the ERROR 4429: 1 the quota per second, 2 the allowance of the month
                                       * (F2, §13b.4, P57); its size is checked in any ERROR, its meaning only in 4429 */
#define DEVUI_TLV_ROLE 0x60u
#define DEVUI_TLV_USER_PSEUDONYM 0x61u
#define DEVUI_TLV_REOPENED 0x62u
#define DEVUI_TLV_SESSION_KIND 0x63u
#define DEVUI_TLV_REASON 0x64u
#define DEVUI_TLV_ORDER_OBJECT 0x65u /* the signed order, up to 4,093 B, in TRUST_ORDER only (F2, 1.2, §13b.2) */
/* 76 B (F3 T4.9, §13c.8, P72 B; answer 2 of 27/10): in the HELLO_ACK with OWNED = 0, the OWNER_GEN that ends (u32 LE)
 * || the owner key's fingerprint || r || s over that generation's end (devui_owner.h) */
#define DEVUI_TLV_UNOWN_SIG 0x66u
#define DEVUI_UNOWN_SIG_LEN 76u
/* 76 B as UNOWN_SIG, over "devui.1/unown-wifi\0" || device_id || OWNER_GEN (§13c.8, B2, P88): in the HELLO_ACK with
 * OWNED = 0 of a device that set bit 8 of OPTIONS (FORGET_WIFI), the end of the ownership asks it to forget its stored
 * network; read only on the HELLO_ACK that takes it to the limbo */
#define DEVUI_TLV_UNOWN_WIFI 0x68u
#define DEVUI_TLV_OWNER_KEY_POINT 0x67u /* 65 B, in OWNER_KEY: the new owner key, an uncompressed P-256 point */
#define DEVUI_TLV_CREDIT_BYTES 0x70u
#define DEVUI_TLV_ACK_LEVEL 0x71u
#define DEVUI_TLV_ERROR_CODE 0x72u
#define DEVUI_TLV_RETRY_AFTER_MS 0x73u
#define DEVUI_TLV_TEXT 0x74u
#define DEVUI_TLV_RECONNECT_WITHIN_MS 0x75u
#define DEVUI_TLV_GW_CLOCK_MS 0x76u /* u32, the gateway's ms since the connection opened */
/* The business event (F3 T2.1, §13c, P64): its text, 1 to 128 B of UTF-8 with no control character (devui_audit_text_ok);
 * the device's own clock, u64 ms since 1970, only as what the device said; and, in the HELLO_ACK with an owner of a cloud
 * that takes AUDIT, its quota, 4 B: burst (u16) and events per hour (u16). */
#define DEVUI_TLV_AUDIT_TEXT 0x80u
#define DEVUI_TLV_AUDIT_DEVICE_MS 0x81u
#define DEVUI_TLV_AUDIT_QUOTA 0x82u
#define DEVUI_AUDIT_TEXT_MAX 128u
/* The phone's resources (recursos-1.md §2 and §4, P96) */
#define DEVUI_TLV_NOTIFY_TEXT 0xCAu  /* 1 to 120 B, by the AUDIT_TEXT's rule; never in the vault mode */
#define DEVUI_TLV_NOTIFY_KIND 0xCBu  /* u8: the kind the product names; absent: 0; required in the vault mode */
#define DEVUI_TLV_NOTIFY_LEVEL 0xCCu /* u8: 0 a notice, 1 an alert; absent or unknown: 0 */
#define DEVUI_TLV_NOTIFY_ROUTE 0xCDu /* 1 to 256 B: the screen the touch opens (devui_route_ok) */
/* 10 B in the HELLO_ACK, five u16: burst, per hour and per day of the notices; per hour and per day of the alerts. It is
 * the announcement that this cloud takes NOTIFY; what the product does not declare comes as 0. */
#define DEVUI_TLV_NOTIFY_QUOTA 0xCEu
#define DEVUI_TLV_PHONE_KIND 0xCFu  /* u8, DEVUI_PHONE_* of devui.h; one this version does not know goes to the app too */
#define DEVUI_TLV_PHONE_REF 0xD0u   /* 1 to 16 B of printable ASCII: the alarm's id */
#define DEVUI_TLV_PHONE_AT_MS 0xD1u /* u64, ms since 1970 */
#define DEVUI_NOTIFY_TEXT_MAX 120u
#define DEVUI_NOTIFY_QUOTA_LEN 10u
#define DEVUI_ROUTE_MAX 256u
#define DEVUI_PHONE_REF_MAX 16u
/* The binary contract (contrato-1.md §4, P95). PUBLISH_QUOTA in the HELLO_ACK, only to who set DEVUI_OPT_CONTRACT. */
#define DEVUI_TLV_PUBLISH_QUOTA 0x84u   /* 4 B: messages per second (u16), the largest payload (u16) */
#define DEVUI_TLV_CONTRACT_ID 0x85u     /* 35 to 66 B: version (u16), SHA-256 of the contract, its name */
#define DEVUI_TLV_HISTORY_BASE 0x86u    /* 20 B: series, next number, owner's generation (u32), reference (u64) */
#define DEVUI_TLV_HISTORY_LIMITS 0x87u  /* 8 B: largest sample (u16), memory (u32), largest block (u16) */
#define DEVUI_TLV_CONTRACT_RESULT 0x88u /* u8, DEVUI_CONTRACT_OK ... of devui_contract.h */
#define DEVUI_TLV_CONTRACT_RATES 0x89u  /* 33 B: eight u32 in the order of devui_contract_rates_t, and `live` (u8) */
#define DEVUI_TLV_WATCH 0x8Au           /* u8: 0 nobody watches, 1 somebody */
#define DEVUI_TLV_WANT_WHOLE 0x8Bu      /* 0 B: send the whole state */
#define DEVUI_TLV_HISTORY_ACK 0x8Cu     /* 1 to 8 of 13 B: result (u8), series, first, last (u32 each) */
#define DEVUI_TLV_WANT_ACTIONS 0x8Du    /* u8: 1 somebody gets the board's actions, 0 nobody (contrato-2.md §5) */
#define DEVUI_TLV_CONTRACT_FORMAT 0x8Eu /* u8: 2, of a schema; not there, the format 1 (contrato-2.md §6) */
#define DEVUI_CONTRACT_ID_MIN 35u
#define DEVUI_CONTRACT_ID_MAX 66u
#define DEVUI_CONTRACT_RATES_LEN 33u
#define DEVUI_HISTORY_ACK_LEN 13u
#define DEVUI_HISTORY_ACKS_MAX 8u
/* The call of one device to another (F3 B18 stage 4, §13f, P73). */
#define DEVUI_TLV_CALL_ALIAS 0x90u      /* 1 to 32 B of a-z, 0-9 and '-': the link's alias at the caller */
#define DEVUI_TLV_CALL_FLAGS 0x91u      /* u8: only TEXT counts; the others are ignored */
#define DEVUI_TLV_CALL_TIMEOUT_MS 0x92u /* u32: 0 or absent = 10,000; above it, 10,000 */
#define DEVUI_TLV_CALL_DATA 0x93u       /* 0 to 4,096 B, opaque */
#define DEVUI_TLV_CALL_RESULT 0x94u     /* u8, DEVUI_CALL_RESULT_* below */
#define DEVUI_TLV_CALL_ID 0x95u         /* u32, the id of the CALL a CALL_REPLY answers; never 0 */
#define DEVUI_TLV_DB_QUERY 0x96u        /* 1 to 4,096 B of JSON: the request to the simple database (§13k.4, P82) */
#define DEVUI_TLV_DB_ID 0x97u           /* u32, the id of the DB a DB_REPLY answers; never 0 */
#define DEVUI_TLV_DB_RESULT 0x98u       /* u8, DEVUI_DB_RESULT_* below */
#define DEVUI_TLV_DB_ANSWER 0x99u       /* 0 B to the MAX_RX_MSG, JSON: the answer or the error with its field */
/* The account's preferences, in PREFS only (T20.1 of the time zone, §13l.2, P83): ASCII text, each by its rule
 * (devui_time_zone_ok, devui_posix_tz_ok, devui_locale_ok); a size out of the range is a TLV of the wrong size. */
#define DEVUI_TLV_TIME_ZONE 0x9Bu /* 1 to 64 B: the IANA name of the owner account's zone (America/Sao_Paulo) */
#define DEVUI_TLV_POSIX_TZ 0x9Cu  /* 1 to 64 B: the zone's rule in the POSIX TZ form (<-03>3), the TZif footer */
#define DEVUI_TLV_LOCALE 0x9Du    /* 2 to 35 B: the owner account's language tag (pt-BR, en) */
#define DEVUI_TIME_ZONE_MAX 64u
#define DEVUI_POSIX_TZ_MAX 64u
#define DEVUI_LOCALE_MAX 35u
/* The attachments of the release offered (SDK 1.7.0; spec §13m.2, firmware-1.md §10): in the FW_OFFER only, in the
 * mode 1, to a device that announces FW_CAP_ATTACH. Its value: n (1 to 4) and, for each, name_len || name ||
 * version_len || version || size (u32) || sha256 (32 B) || url_len (u16) || url (devui_fw_attach_read). */
#define DEVUI_TLV_FW_ATTACH 0x9Eu
#define DEVUI_FW_ATTACH_MAX 4u
#define DEVUI_FW_ATTACH_NAME_MAX 12u
/* the longest value: 4 entries of 1 + 12 + 1 + 32 + 4 + 32 + 2 + 2,048 B, and the count */
#define DEVUI_FW_ATTACH_TLV_MAX (1u + 4u * (1u + 12u + 1u + 32u + 4u + 32u + 2u + 2048u))
/* The firmware update (§13m, P87): a block of its own, 0xA0-0xAF. In the HELLO (§13m.1): FW_CAPS, FW_PARTITION,
 * FW_SPACE, FW_KEY_ID (8 x n B, n of 1 to 4), FW_LAST, FW_RELEASE (never 0) and FW_SECURITY_VERSION; in the FW_OFFER
 * (§13m.2): FW_RELEASE, FW_MODE, FW_SIZE, FW_SHA256, FW_SECURITY_VERSION, FW_KEY_ID (exactly 8 B), FW_VERSION (0x12)
 * and FW_URL (9 to 2,048 B); in the FW_STATUS (§13m.3): FW_RELEASE, FW_STATE, FW_REASON, FW_PROGRESS, FW_ERROR,
 * FW_DETAIL, RETRY_AFTER_MS and TEXT; in the FW_WANT (§13m.4): FW_RELEASE, OFFSET and CREDIT_BYTES. The sizes of each
 * frame are devui_tlv_size_ok's. */
#define DEVUI_TLV_FW_CAPS 0xA0u
#define DEVUI_TLV_FW_PARTITION 0xA1u
#define DEVUI_TLV_FW_SPACE 0xA2u
#define DEVUI_TLV_FW_KEY_ID 0xA3u
#define DEVUI_TLV_FW_LAST 0xA4u
#define DEVUI_TLV_FW_RELEASE 0xA5u
#define DEVUI_TLV_FW_SECURITY_VERSION 0xA6u
#define DEVUI_TLV_FW_MODE 0xA7u
#define DEVUI_TLV_FW_URL 0xA8u
#define DEVUI_TLV_FW_SIZE 0xA9u
#define DEVUI_TLV_FW_SHA256 0xAAu
#define DEVUI_TLV_FW_STATE 0xABu
#define DEVUI_TLV_FW_REASON 0xACu
#define DEVUI_TLV_FW_PROGRESS 0xADu
#define DEVUI_TLV_FW_ERROR 0xAEu
#define DEVUI_TLV_FW_DETAIL 0xAFu
#define DEVUI_FW_URL_MIN 9u
#define DEVUI_FW_URL_MAX 2048u
#define DEVUI_FW_PARTITION_MAX 16u
#define DEVUI_FW_KEY_ID_LEN 8u
#define DEVUI_FW_KEYS_MAX 4u
/* the requests through the cloud (§13o): the block 0xB0–0xBD */
#define DEVUI_TLV_FETCH_QUOTA 0xB0u    /* 4 B: burst (u16) ‖ requests per minute (u16), in the HELLO_ACK */
#define DEVUI_TLV_FETCH_URL 0xB1u      /* ASCII, 9 to 1,024 B, starting with https:// */
#define DEVUI_TLV_FETCH_METHOD 0xB2u   /* u8: 1 GET, 2 POST; absent, GET */
#define DEVUI_TLV_FETCH_HEADERS 0xB3u  /* n (u8, 1 to 4), then name_len u8 ‖ name ‖ value_len u16 ‖ value each */
#define DEVUI_TLV_FETCH_BODY 0xB4u     /* 1 to 4,096 B, only in a POST */
#define DEVUI_TLV_FETCH_TAG 0xB5u      /* 32 B, a SHA-256 */
#define DEVUI_TLV_FETCH_MAX 0xB6u      /* u32, never 0; absent, 65,536 */
#define DEVUI_TLV_FETCH_ID 0xB7u       /* u32, the id of the FETCH; never 0 */
#define DEVUI_TLV_FETCH_RESULT 0xB8u   /* u8, DEVUI_FETCH_RESULT_* */
#define DEVUI_TLV_FETCH_STATUS 0xB9u   /* u16, the HTTP status of the origin */
#define DEVUI_TLV_FETCH_TYPE 0xBAu     /* ASCII, 1 to 64 B */
#define DEVUI_TLV_FETCH_SIZE 0xBBu     /* u32, the body's size */
#define DEVUI_TLV_FETCH_LOCATION 0xBCu /* ASCII, 1 to 1,024 B, the Location of a POST's 3xx */
#define DEVUI_TLV_FETCH_FLAGS 0xBDu    /* u8, bit 0 REWIND */
#define DEVUI_FETCH_FLAG_REWIND 0x01u
/* The direct channel (§13p.2, P90). The SDP and the candidates carry IP addresses: never in a log. */
#define DEVUI_TLV_CAN_SEND 0x77u      /* u8: 1 the tab may send (§12.1) */
#define DEVUI_TLV_RTC_OP 0xC0u        /* u8, DEVUI_RTC_* */
#define DEVUI_TLV_RTC_CHANNEL 0xC1u   /* 16 B, random, the cloud's: the channel's number */
#define DEVUI_TLV_RTC_KIND 0xC2u      /* u8: 1 live, 2 transfers */
#define DEVUI_TLV_RTC_LEASE_S 0xC3u   /* u16: how long the grant holds with no renewal */
#define DEVUI_TLV_RTC_ICE 0xC4u       /* JSON, up to 2,048 B: iceServers */
#define DEVUI_TLV_RTC_SDP 0xC5u       /* up to 4,096 B, opaque to the cloud */
#define DEVUI_TLV_RTC_CANDIDATE 0xC6u /* up to 512 B, opaque to the cloud; empty: no more of them */
#define DEVUI_TLV_RTC_RESULT 0xC7u    /* u8, why it was refused (§13p.4) */
#define DEVUI_TLV_RTC_ATTEMPT 0xC8u   /* u16, from 1 on */
#define DEVUI_RTC_ASK 1u
#define DEVUI_RTC_GRANT 2u
#define DEVUI_RTC_OFFER 3u
#define DEVUI_RTC_ANSWER 4u
#define DEVUI_RTC_CANDIDATE 5u
#define DEVUI_RTC_CLOSE 6u
#define DEVUI_RTC_REFUSE 7u
#define DEVUI_RTC_CHANNEL_LEN 16u
#define DEVUI_RTC_ICE_MAX 2048u
#define DEVUI_RTC_SDP_MAX 4096u
#define DEVUI_RTC_CANDIDATE_MAX 512u
#define DEVUI_RTC_PAYLOAD_MAX 6144u /* the payload reassembled (§13p.2) */
#define DEVUI_FETCH_METHOD_GET 1u
#define DEVUI_FETCH_METHOD_POST 2u
/* FETCH_RESULT values (§13o.3). A value this version does not know is no wire error: it reaches the app unnamed. */
#define DEVUI_FETCH_RESULT_OK 0u
#define DEVUI_FETCH_RESULT_SAME 1u        /* igual: the body is the one the device has (FETCH_TAG); no body */
#define DEVUI_FETCH_RESULT_INVALID 2u     /* invalido */
#define DEVUI_FETCH_RESULT_FORBIDDEN 3u   /* proibido: off the product's list, or no owner */
#define DEVUI_FETCH_RESULT_QUOTA 4u       /* cota: the month's allowance */
#define DEVUI_FETCH_RESULT_LIMIT 5u       /* limite: RETRY_AFTER_MS */
#define DEVUI_FETCH_RESULT_UNAVAILABLE 6u /* indisponivel: RETRY_AFTER_MS when known */
#define DEVUI_FETCH_RESULT_TOO_LARGE 7u   /* grande_demais */
/* DB_RESULT values (§13k.2). A value this version does not know is no wire error: it reaches the app unnamed. */
#define DEVUI_DB_RESULT_OK 0u
#define DEVUI_DB_RESULT_INVALID 1u     /* invalido: not JSON, unknown op, a field off the table's schema */
#define DEVUI_DB_RESULT_FORBIDDEN 2u   /* proibido: the scope, the table or the operation are not allowed */
#define DEVUI_DB_RESULT_NOT_FOUND 3u   /* nao_existe: no such table, or no such record in the scope */
#define DEVUI_DB_RESULT_QUOTA 4u       /* cota: the plan's quota of whoever pays for the unit */
#define DEVUI_DB_RESULT_LIMIT 5u       /* limite: 60 writes a minute per device, or 4 requests in flight; RETRY_AFTER_MS */
#define DEVUI_DB_RESULT_UNAVAILABLE 6u /* indisponivel: the database service is out; RETRY_AFTER_MS when known */
#define DEVUI_DB_RESULT_TOO_LARGE 7u   /* grande_demais */
/* CALL_RESULT values (§13f.2), the names of the device API's errors. A value this version does not know is no wire
 * defect: the SDK hands it to the app as an error with no name. */
#define DEVUI_CALL_RESULT_OK 0u
#define DEVUI_CALL_RESULT_OFFLINE 1u      /* the callee is not connected, or dropped during the call (D8 of 27/10) */
#define DEVUI_CALL_RESULT_NO_REPLY 2u     /* no_reply: no REPLY in time, 4408, or a drop after the message left */
#define DEVUI_CALL_RESULT_NOT_LINKED 3u   /* not_linked: no link with this alias on this caller */
#define DEVUI_CALL_RESULT_FORBIDDEN 4u    /* forbidden */
#define DEVUI_CALL_RESULT_LIMIT 5u        /* limit, with RETRY_AFTER_MS when there is a wait */
#define DEVUI_CALL_RESULT_UNSUPPORTED 6u  /* unsupported: the callee's SDK serves no SESSION_KIND 3 */
#define DEVUI_CALL_RESULT_BUSY 7u         /* busy: the callee's sessions are full */
#define DEVUI_CALL_RESULT_TOO_LARGE 8u    /* too_large */
/* Is this the alias of a link (§13f.1)? 1 to DEVUI_CALL_ALIAS_MAX bytes of a-z, 0-9 and '-'. */
bool devui_call_alias_ok(const uint8_t *s, size_t len);
/* The form of a FETCH_HEADERS (§13o.2): devui_rx checks it on the cloud's side, devui_conn builds it on the device's. */
bool devui_fetch_headers_ok(const uint8_t *v, size_t len);

/* SESSION_KIND values (§7.1): 0 a browser's tab (the default when absent), 1 the tunnel (reserved, D24: refused with
 * 4400), 2 a call of the HTTP API with a device key (F3 B18, decision A4 of 26/10). Any other is refused with 4400. */
#define DEVUI_SESSION_KIND_BROWSER 0u
#define DEVUI_SESSION_KIND_TUNNEL 1u
#define DEVUI_SESSION_KIND_API 2u
/* 3: another device, by a link its owner made (F3 B18 stage 4, §13f.3, P73, decision D2 of 27/10). */
#define DEVUI_SESSION_KIND_DEVICE 3u
/* 4: a tab of the local mode, on the LAN or the app's AP (F3 T9.2, P77, spec §13g): only in the SDK's API, never on the
 * cloud's wire (the cloud never sends it; a SESSION_OPEN with it is refused as any kind the SDK does not open). */
#define DEVUI_SESSION_KIND_LOCAL 4u

/* PAIR_OP values (§6.4): CODE and CONFIRM go up, BUTTON, RESULT and CODE_ACK come down. */
#define DEVUI_PAIR_OP_CODE 1u
#define DEVUI_PAIR_OP_BUTTON 2u
#define DEVUI_PAIR_OP_CONFIRM 3u
#define DEVUI_PAIR_OP_RESULT 4u
#define DEVUI_PAIR_OP_CODE_ACK 5u /* F2, P63: the cloud registered the code in its PAIR_CODE */

/* Codes (§11): one registry for ERROR, close and the JS lib. */
#define DEVUI_CODE_NORMAL 1000u
#define DEVUI_CODE_GOING_AWAY 1001u
#define DEVUI_CODE_UNSUPPORTED_DATA 1003u
#define DEVUI_CODE_RESTARTING 1012u
#define DEVUI_CODE_TRY_LATER 1013u
#define DEVUI_CODE_BAD_FRAME 4400u
#define DEVUI_CODE_UNAUTHENTICATED 4401u
#define DEVUI_CODE_REVOKED 4403u
#define DEVUI_CODE_UNKNOWN_SESSION 4404u
#define DEVUI_CODE_FORBIDDEN 4405u
#define DEVUI_CODE_EXPIRED 4408u
/* A message older than this when the device reads it is dropped with 4408, as in the relay's queue (D8, P30). */
#define DEVUI_TTL_MS 10000u
#define DEVUI_CODE_REPLACED 4409u
#define DEVUI_CODE_UNLINKED 4410u
#define DEVUI_CODE_TOO_LARGE 4413u
#define DEVUI_CODE_VERSION 4426u
#define DEVUI_CODE_QUOTA 4429u
#define DEVUI_CODE_BLOCKED 4451u
#define DEVUI_CODE_DEVICE_OFFLINE 4503u

typedef struct {
    uint8_t type;
    uint8_t flags;
    uint16_t session;
    uint32_t id;
} devui_hdr_t;

/* Little-endian helpers. */
uint16_t devui_get_u16(const uint8_t *p);
uint32_t devui_get_u32(const uint8_t *p);
uint64_t devui_get_u64(const uint8_t *p);
void devui_put_u16(uint8_t *p, uint16_t v);
void devui_put_u32(uint8_t *p, uint32_t v);
void devui_put_u64(uint8_t *p, uint64_t v);

/* Header. decode returns false when len < 8. */
bool devui_hdr_decode(const uint8_t *buf, size_t len, devui_hdr_t *out);
void devui_hdr_encode(const devui_hdr_t *h, uint8_t out[DEVUI_HDR_SIZE]);

/* TLV iteration over a payload. */
typedef struct {
    const uint8_t *p;
    size_t left;
} devui_tlv_iter_t;

typedef struct {
    uint8_t type;
    uint16_t len;
    const uint8_t *value;
} devui_tlv_t;

typedef enum {
    DEVUI_TLV_END = 0,
    DEVUI_TLV_OK = 1,
    DEVUI_TLV_TRUNCATED = -1
} devui_tlv_status_t;

void devui_tlv_iter_init(devui_tlv_iter_t *it, const uint8_t *payload, size_t len);
devui_tlv_status_t devui_tlv_next(devui_tlv_iter_t *it, devui_tlv_t *out);

/* Appends one TLV to out[*used..cap). Returns false, writing nothing, if it does not fit. */
bool devui_tlv_put(uint8_t *out, size_t cap, size_t *used, uint8_t type, const void *value, uint16_t len);

/* Schema (§4.1, §5). */
bool devui_type_is_known(uint8_t type);
/* Is this TLV known and allowed in this frame type? */
bool devui_tlv_allowed(uint8_t frame_type, uint8_t tlv_type);
/* Size rule of a known TLV: returns true and sets *fixed (bytes) or, for text, *fixed = 0 and *max. */
bool devui_tlv_size_rule(uint8_t tlv_type, uint16_t *fixed, uint16_t *max);
/* The size of a TLV allowed in a frame, by devui_tlv_size_rule and the rules of the frame that narrow it (the OTA's,
 * §13m: the FW_KEY_ID of 8 B in a FW_OFFER and of 8 x n B, n of 1 to 4, in the HELLO; an FW_PARTITION of 1 B or more;
 * an FW_URL of 9 B or more). */
bool devui_tlv_size_ok(uint8_t frame_type, uint8_t tlv_type, uint16_t len);
/* Is this the text of an AUDIT (§13c, P64)? 1 to DEVUI_AUDIT_TEXT_MAX bytes of UTF-8 (no overlong form, no surrogate,
 * nothing above U+10FFFF) with no control character (U+0000-U+001F, U+007F-U+009F) and none of the invisible ones that
 * break or reorder a line (answer 14 of 26/10): U+2028, U+2029, the bidirectional controls (Unicode's Bidi_Control:
 * U+061C, U+200E, U+200F, U+202A-U+202E, U+2066-U+2069) and the BOM U+FEFF; the zero width joiner U+200D of the emoji
 * is text. The event becomes one line of the log and of its export, and a line break inside it would forge another. */
bool devui_audit_text_ok(const uint8_t *s, size_t len);
/* The same rule with another ceiling in bytes: the text of a NOTIFY and of an alarm (recursos-1.md §2, §3). *chars (or
 * NULL): its characters (code points). */
bool devui_line_ok(const uint8_t *s, size_t len, size_t max, size_t *chars);
/* Is this a route of the device's UI, as the wire has it (§13q.2)? 1 to DEVUI_ROUTE_MAX bytes of printable ASCII, a '/'
 * first and never two, with no space, quote (", ', `), '#', '&', '<', '>', '?' nor '\', and a '%' only before two hex
 * digits. */
bool devui_route_ok(const uint8_t *s, size_t len);
/* The same for a route as an app may write it, with the '/' in front or without it ("cameras/3"), as the page's lib takes
 * both. *slash: true when whoever writes it on the wire puts the '/' first, which counts in DEVUI_ROUTE_MAX. */
bool devui_route_app_ok(const uint8_t *s, size_t len, bool *slash);

/* The rules of the PREFS's three texts (T20.1 of the time zone, spec §13l.2 and §13l.3, P83), ASCII only:
 * - an IANA zone name, 1 to DEVUI_TIME_ZONE_MAX bytes: [A-Za-z][A-Za-z0-9_+-]*(/[A-Za-z][A-Za-z0-9_+-]*)*. The device
 *   has no IANA database and never checks that the name exists;
 * - a POSIX TZ rule, 1 to DEVUI_POSIX_TZ_MAX bytes, by the grammar of §13l.3: std offset [dst [offset] "," date
 *   ["/" time] "," date ["/" time]], names of 3 to 6 letters or <3 to 6 of A-Z a-z 0-9 + ->, an offset's hour of 0
 *   to 24 (1 or 2 digits), a time's of 0 to 167 (1 to 3 digits, RFC 8536 §3.3.1, a sign allowed), minutes and seconds
 *   of 2 digits up to 59, the dates Jn (1 to 365), n (0 to 365) or Mm.w.d (1 to 12, 1 to 5, 0 to 6); a summer time
 *   needs both dates, and nothing comes after the rule;
 * - a language tag, 2 to DEVUI_LOCALE_MAX bytes: [a-z]{2,3}(-[A-Za-z0-9]{2,8})*. */
bool devui_time_zone_ok(const uint8_t *s, size_t len);
bool devui_posix_tz_ok(const uint8_t *s, size_t len);
bool devui_locale_ok(const uint8_t *s, size_t len);

/* The preferences of a PREFS (§13l.2), each NUL-terminated. */
typedef struct {
    char time_zone[DEVUI_TIME_ZONE_MAX + 1];
    char posix_tz[DEVUI_POSIX_TZ_MAX + 1];
    char locale[DEVUI_LOCALE_MAX + 1];
} devui_prefs_frame_t;
/* The whole check of a PREFS's payload, the receiver's steps 9 and 10 for this frame: the TLVs well formed, the three
 * present once each, each by its rule; any other TLV ignored. True, with out filled when not NULL; false: the frame is
 * refused with 4400 and nothing of it counts (out untouched). */
bool devui_prefs_parse(const uint8_t *payload, size_t len, devui_prefs_frame_t *out);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_PROTO_H */
