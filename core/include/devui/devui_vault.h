#ifndef DEVUI_VAULT_H
#define DEVUI_VAULT_H

/* The vault mode (F3 T8.2, P79, spec §13i): end-to-end encryption of the browser sessions of one product, with the
 * portal's frame. The device is the responder of Noise_XXpsk3_25519_AESGCM_SHA256 (devui_noise.h) over the payload of
 * DATA with E2E (the envelope below); the PSK is born here and leaves only off the cloud (its text, devui_conn_vault_psk_text);
 * the device's static X25519 key is attested by its P-256 identity key; an access list on the device ties each user's
 * static key to a role. This file holds the pieces with no connection: the envelope MSG, the PSK's text, the keys in the
 * storage HAL, the attestation, the access list and the state of each session. devui_conn.c drives them. */

#include "devui/devui_hal.h"
#include "devui/devui_noise.h"
#include "devui/devui_proto.h"
#include "devui/devui_rx.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The envelope: kind (u8) || body (§3.2 of the proposal). */
#define DEVUI_VAULT_HS1 1u   /* tab -> device: Noise message 1, empty payload (1 + 48 B) */
#define DEVUI_VAULT_HS2 2u   /* device -> tab: message 2, the attestation as payload (1 + 225 B) */
#define DEVUI_VAULT_HS3 3u   /* tab -> device: message 3, empty payload (1 + 64 B) */
#define DEVUI_VAULT_MSG 4u   /* both ways: n (u64 LE) || AES-256-GCM(iflags || data) */
#define DEVUI_VAULT_ALERT 5u /* device -> tab: code (u8), in clear */
#define DEVUI_VAULT_HS1_LEN 49u
#define DEVUI_VAULT_HS2_LEN 226u
#define DEVUI_VAULT_HS3_LEN 65u
/* ALERT codes */
#define DEVUI_VAULT_ALERT_HANDSHAKE 1u /* handshake refused (PSK or MAC) */
#define DEVUI_VAULT_ALERT_ACCESS 2u    /* access denied (the access list) */
#define DEVUI_VAULT_ALERT_NO_KEYS 3u   /* no keys in this session: do the handshake again */
/* What MSG adds to the data: kind, n, iflags and the tag. The largest clear message is MAX_RX_MSG (or MAX_TX_MSG) less
 * this. */
#define DEVUI_VAULT_OVERHEAD 26u
/* MSG's AD: the header's REQUEST and REPLY bits. iflags: TEXT and STATE, in the header's positions. */
#define DEVUI_VAULT_AD_MASK (DEVUI_F_REQUEST | DEVUI_F_REPLY)
#define DEVUI_VAULT_IFLAGS (DEVUI_F_TEXT | DEVUI_F_STATE)
/* The Noise prologue: "devui.1/vault\0" (14 B) || device_id (16 B) */
#define DEVUI_VAULT_PROLOGUE_LEN 30u
/* What the attestation signs: SHA-256("devui.1/vault-key\0" || device_id || static X25519 key) */
#define DEVUI_VAULT_ATTEST_LEN 129u /* PUBKEY (65) || SIGNATURE (64) */
/* The PSK's text: base32 Crockford of PSK || SHA-256(PSK)[0..2], 55 characters in 11 groups of 5 with hyphens */
#define DEVUI_VAULT_PSK_TEXT 66u /* 55 + 10 hyphens + NUL */
/* The access list (§5): user static keys with their role, at most this many */
#ifndef DEVUI_VAULT_ACL_MAX
#define DEVUI_VAULT_ACL_MAX 8u
#endif
/* Handshakes in progress at once (each ~170 B, only while it lasts): a new HS1 with none free takes the oldest one's
 * place, whose session goes back to NONE (its HS3 then gets ALERT 3). */
#ifndef DEVUI_VAULT_HS_SLOTS
#define DEVUI_VAULT_HS_SLOTS 2u
#endif
/* The keys in the storage HAL. The PSK and the static key survive the factory reset (the PSK may be on a label:
 * devui_reset_keeps_key); the access list does not. */
#define DEVUI_STORE_VAULT_PSK_KEY "devui.vpsk" /* 32 B */
#define DEVUI_STORE_VAULT_KEY_KEY "devui.vkey" /* the static X25519 private key, 32 B */
#define DEVUI_STORE_VAULT_ACL_KEY "devui.vacl" /* n (u8), then n x (32 B key || role u8) */
/* the app's READER_DATA bit (devui.h's DEVUI_OPT_READER_DATA) */
#define DEVUI_VAULT_OPT_READER 0x01u
#define DEVUI_ROLE_OWNER 1u
#define DEVUI_ROLE_OPERATOR 2u
#define DEVUI_ROLE_READER 3u

/* Why an MSG was dropped (vault-1.vec's drop reasons) */
typedef enum {
    DEVUI_VAULT_OPEN_OK = 0,
    DEVUI_VAULT_OPEN_SHORT, /* fewer than 26 B */
    DEVUI_VAULT_OPEN_KIND,  /* not kind 4 */
    DEVUI_VAULT_OPEN_NONCE, /* n = 2^64 - 1 */
    DEVUI_VAULT_OPEN_REPLAY, /* n not above the last accepted */
    DEVUI_VAULT_OPEN_MAC    /* the tag (or the AD) does not verify */
} devui_vault_open_t;

typedef enum {
    DEVUI_VAULT_NONE = 0,
    DEVUI_VAULT_WAIT_HS3,
    DEVUI_VAULT_READY
} devui_vault_state_t;

typedef struct {
    bool used;
    uint16_t session;
    uint8_t state;      /* devui_vault_state_t */
    uint8_t cloud_role; /* the SESSION_OPEN's ROLE */
    uint8_t role;       /* READY: the effective role (the larger number of the list's and the cloud's) */
    bool reopened;      /* the SESSION_OPEN's REOPENED */
    bool has_user;
    bool told;          /* the app saw it open (READY): its close is told too */
    uint8_t user[8];    /* the SESSION_OPEN's USER_PSEUDONYM */
    uint8_t hs;         /* WAIT_HS3: its handshake slot + 1 */
    bool rx_any;        /* an MSG was accepted: rx_last holds its n */
    uint64_t rx_last;
    uint64_t tx_next;
    uint8_t k_i2r[32];
    uint8_t k_r2i[32];
} devui_vault_sess_t;

typedef struct {
    bool used;
    uint32_t age;
    devui_noise_resp_t hs;
} devui_vault_hs_t;

typedef struct {
    bool on;
    bool enroll; /* the access list takes new keys (default true; devui_vault_enroll) */
    uint8_t psk[32];
    uint8_t s[32];     /* the static X25519 private key */
    uint8_t s_pub[32];
    uint8_t id_pub[65]; /* the P-256 identity key (the HAL's public_key), the attestation's PUBKEY */
    uint8_t sig[64];   /* the attestation's signature, made once per static key */
    uint8_t prologue[DEVUI_VAULT_PROLOGUE_LEN];
    uint8_t n_acl;
    uint8_t acl_key[DEVUI_VAULT_ACL_MAX][32];
    uint8_t acl_role[DEVUI_VAULT_ACL_MAX];
    devui_vault_sess_t sess[DEVUI_RX_MAX_SESSIONS];
    devui_vault_hs_t hs[DEVUI_VAULT_HS_SLOTS];
    uint32_t hs_clock;
} devui_vault_t;

/* --- the pieces with no state ------------------------------------------------------------------------------------ */

/* MSG: out gets 26 + len bytes (out may not overlap data); iflags goes in as given. DEVUI_ERR for n = 2^64 - 1 or the
 * HAL's failure. */
int devui_vault_seal(const devui_crypto_t *k, const uint8_t key[32], uint64_t n, uint8_t flags, uint8_t iflags,
                     const uint8_t *data, size_t len, uint8_t *out);
/* Opens an MSG of len bytes with the header's flags (the AD is flags & 0x60), against the last n accepted (has_last
 * false: none yet). OK: *iflags (TEXT and STATE only), *n, and the data at out + 1 (out has room for len - 25 bytes:
 * the inner iflags byte, then the len - 26 bytes of data; out may be env + 9); a reason otherwise, and out is never
 * handed out. */
devui_vault_open_t devui_vault_open(const devui_crypto_t *k, const uint8_t key[32], bool has_last, uint64_t last,
                                    const uint8_t *env, size_t len, uint8_t flags, uint8_t *iflags, uint8_t *out,
                                    uint64_t *n);
/* The PSK's text (§4): 55 characters of Crockford base32 in 11 groups of 5, NUL-terminated. DEVUI_ERR when the hash
 * fails. */
int devui_vault_psk_encode(const devui_crypto_t *k, const uint8_t psk[32], char out[DEVUI_VAULT_PSK_TEXT]);
/* The other way, as the portal reads it: case, hyphens and spaces ignored, O read as 0, I and L as 1; true with the PSK
 * when the 55 characters and the check are right. */
bool devui_vault_psk_decode(const devui_crypto_t *k, const char *text, uint8_t psk[32]);
/* The attestation's digest (§3.4). */
int devui_vault_attest_digest(const devui_crypto_t *k, const uint8_t device_id[16], const uint8_t static_pub[32],
                              uint8_t out[32]);

/* --- the vault of one device ------------------------------------------------------------------------------------- */

/* Takes the PSK and the static key from the storage, or draws them (the HAL's random, under the entropy guard) and
 * stores them when absent, or always with fresh; then the access list, the prologue and the attestation's signature.
 * DEVUI_OK; DEVUI_ERR_NO_ENTROPY; DEVUI_ERR (the HAL lacks x25519 or aead, a store failed, the signature failed). */
int devui_vault_init(devui_vault_t *v, const devui_hal_t *hal, const uint8_t device_id[16], bool fresh);
/* Erases the access list (and its storage). */
void devui_vault_acl_clear(devui_vault_t *v, const devui_hal_t *hal);

/* What devui_vault_rx asks of the connection after a DATA with E2E. */
typedef struct {
    size_t reply_len;  /* an envelope to send on the session (HS2 or ALERT), written at the reply buffer; 0 none */
    uint8_t alert;     /* the ALERT sent, for the log; 0 none */
    bool opened;       /* the session became READY: tell the app, with the effective role */
    bool closed;       /* a session the app saw open left READY (a new HS1): tell the app it closed */
    bool consumed;     /* a handshake frame taken (its ACK, if asked, may go) */
    bool deliver;      /* an MSG opened: iflags, and len bytes at plain + 1 */
    uint8_t iflags;
    size_t len;
    const char *drop;  /* dropped, with why (for the log); NULL when not */
} devui_vault_rx_t;

devui_vault_sess_t *devui_vault_sess(devui_vault_t *v, uint16_t session);
/* SESSION_OPEN from the cloud: the session starts in NONE, with what the cloud said of it. */
void devui_vault_session_open(devui_vault_t *v, uint16_t session, uint8_t role, bool reopened, const uint8_t *user);
/* The session ended (closed by either side): forgotten, its keys wiped. True when the app had seen it open. */
bool devui_vault_session_close(devui_vault_t *v, uint16_t session);
/* Every session and handshake forgotten (a connection's end, a reset). */
void devui_vault_sessions_clear(devui_vault_t *v);
/* One whole DATA with E2E of an open session (env, len; hflags the header's flags). reply: room for an HS2
 * (reply_cap >= DEVUI_VAULT_HS2_LEN, else the handshake is refused) or an ALERT; plain: room for len - 25 bytes (the
 * data delivered start at plain + 1). */
void devui_vault_rx(devui_vault_t *v, const devui_hal_t *hal, uint16_t session, uint8_t hflags, uint32_t options,
                    const uint8_t *env, size_t len, uint8_t *reply, size_t reply_cap, uint8_t *plain,
                    devui_vault_rx_t *out);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_VAULT_H */
