#ifndef DEVUI_FW_H
#define DEVUI_FW_H

/* The firmware update's wire and envelope (T37.2 and T37.3 of the OTA, P87): the four frames of spec §13m (FW_OFFER,
 * FW_STATUS, FW_WANT, FW_CHUNK) and the HELLO's TLVs of §13m.1, built and read here; and the signed envelope of
 * firmware-1.md, the 160 B header the cloud puts before the image, with the checks of its §5 before the first byte
 * written and of its §6 during and after (devui_fw_pipe_t). Pure: no platform header, the SHA-256 and the Ed25519 come
 * through the HAL (devui_crypto_t) and the slot through devui_fw_sink_t. The engine that decides an offer and drives
 * a download is devui_ota_engine.h. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "devui/devui_hal.h"
#include "devui/devui_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

/* FW_CAPS bits (§13m.1) */
#define DEVUI_FW_CAP_OTA 0x01u            /* the SDK has devui_ota and handles the FW_OFFER */
#define DEVUI_FW_CAP_URL 0x02u            /* downloads by the URL mode */
#define DEVUI_FW_CAP_CHANNEL 0x04u        /* downloads by the channel mode */
#define DEVUI_FW_CAP_ROLLBACK 0x08u       /* the bootloader goes back by itself (BOOTLOADER_APP_ROLLBACK_ENABLE) */
#define DEVUI_FW_CAP_PENDING_VERIFY 0x10u /* the image running came by OTA and is not confirmed yet */
#define DEVUI_FW_CAP_PROMOTED 0x20u       /* an image verified and promoted waits for the restart */
#define DEVUI_FW_CAP_ATTACH 0x40u         /* writes the release's attachments (FW_ATTACH; SDK 1.7.0) */

/* FW_MODE (§13m.2) */
#define DEVUI_FW_MODE_URL 1u
#define DEVUI_FW_MODE_CHANNEL 2u

/* FW_STATE (§13m.3) */
#define DEVUI_FW_ACCEPTED 1u    /* aceitou */
#define DEVUI_FW_REFUSED 2u     /* recusou, with FW_REASON */
#define DEVUI_FW_DOWNLOADING 3u /* baixando, with FW_PROGRESS */
#define DEVUI_FW_READY 4u       /* pronta: verified again after the end and promoted; the restart is missing */
#define DEVUI_FW_APPLIED 5u     /* aplicada: the new image confirmed itself */
#define DEVUI_FW_REVERTED 6u    /* revertida, FW_ERROR 17 or 18 */
#define DEVUI_FW_FAILED 7u      /* falhou, with FW_ERROR: the board stays on the image it had */

/* FW_REASON of recusou (§13m.3), checked in this order */
#define DEVUI_FW_R_BUSY 1u      /* ocupado: another OTA, or an image promoted waiting for the restart */
#define DEVUI_FW_R_PENDING 2u   /* pendente: the image running is not confirmed yet (PENDING_VERIFY) */
#define DEVUI_FW_R_MODE 3u      /* modo: an FW_MODE unknown, or one the board does not download by */
#define DEVUI_FW_R_KEY 4u       /* chave: the FW_KEY_ID is none of the firmware's keys */
#define DEVUI_FW_R_DOWNGRADE 5u /* rebaixamento: below the board's floor */
#define DEVUI_FW_R_SPACE 6u     /* espaco: FW_SIZE above FW_SPACE */
#define DEVUI_FW_R_SUSPENDED 7u /* suspensa: the board's brake suspended this release */
#define DEVUI_FW_R_APP 8u       /* app: the app's on_offer refused */
#define DEVUI_FW_R_DEFERRED 9u  /* adiada: the app's on_offer deferred; RETRY_AFTER_MS when it said */

/* FW_ERROR of falhou and revertida (§13m.3); 4 to 12 are the envelope's checks (firmware-1.md §5, §6) */
#define DEVUI_FW_E_NET 1u           /* rede */
#define DEVUI_FW_E_HTTP 2u          /* http: another status than 200, in FW_DETAIL */
#define DEVUI_FW_E_TIMEOUT 3u       /* prazo: 30 s without a new byte */
#define DEVUI_FW_E_HEADER 4u        /* cabecalho */
#define DEVUI_FW_E_KEY 5u           /* chave */
#define DEVUI_FW_E_SIGNATURE 6u     /* assinatura */
#define DEVUI_FW_E_CHIP 7u          /* chip */
#define DEVUI_FW_E_DOWNGRADE 8u     /* rebaixamento */
#define DEVUI_FW_E_OFFER 9u         /* oferta */
#define DEVUI_FW_E_SIZE 10u         /* tamanho */
#define DEVUI_FW_E_IMAGE 11u        /* imagem */
#define DEVUI_FW_E_HASH 12u         /* hash */
#define DEVUI_FW_E_FLASH 13u        /* flash: FW_DETAIL has the platform's code */
#define DEVUI_FW_E_MEMORY 14u       /* memoria */
#define DEVUI_FW_E_WINDOW 15u       /* janela: a FW_CHUNK out of the window */
#define DEVUI_FW_E_INTERRUPTED 16u  /* interrompido: the mark ota_em_curso seen at the next boot */
#define DEVUI_FW_E_HEALTH 17u       /* saude: (revertida) is_healthy failed or the deadline passed, the SDK reverted */
#define DEVUI_FW_E_NO_CONFIRM 18u   /* sem_confirmacao: (revertida) restarted before confirming, the bootloader reverted */

/* The envelope (firmware-1.md §3) */
#define DEVUI_FW_HEADER_LEN 160u    /* the whole header of the format 1, with the signature */
#define DEVUI_FW_SIGNED_LEN 96u     /* its fields, offsets 0 to 95, the ones signed */
#define DEVUI_FW_PEEK 24u           /* the image's first bytes read before the first write (§5, steps 8 and 9): the
                                     * whole esp_image_header_t, with the range of the chip's revisions (1.4.0) */
#define DEVUI_FW_IMAGE_MIN 24u      /* an esp_image_header_t */
#define DEVUI_FW_VERSION_MAX 32u
#define DEVUI_FW_CHIP_ESP8266 0x8266u /* outside of the esp_chip_id_t (§3.1) */
#define DEVUI_FW_IMAGE_MAGIC 0xE9u

/* The longest of the HELLO's OTA TLVs (devui_fw_hello_put): CAPS, PARTITION (16), SPACE, KEY_ID (4), LAST, RELEASE,
 * SECURITY_VERSION. */
#define DEVUI_FW_HELLO_MAX (7u + 19u + 7u + 35u + 9u + 7u + 7u)

/* What the board announces in the HELLO (§13m.1). */
typedef struct {
    uint32_t caps;                    /* DEVUI_FW_CAP_*; 0 leaves every OTA TLV out (no OTA) */
    const char *partition;            /* the label of the partition running; NULL or "": absent (the ESP8266) */
    uint32_t space;                   /* the bytes of image that fit where the OTA writes */
    const uint8_t (*key_ids)[8];      /* the fingerprints of the firmware's keys, in the ring's order */
    uint8_t n_keys;                   /* 1 to DEVUI_FW_KEYS_MAX */
    bool has_release;                 /* the image running is the release kept at the promotion (FW_RELEASE) */
    uint32_t release;
    uint32_t security_version;        /* the floor: the highest applied, 0 if none */
    bool has_last;                    /* the outcome of the last OTA taken (FW_LAST) */
    uint8_t last[6];                  /* release (u32 LE) || state || error */
} devui_fw_hello_t;

/* Appends the HELLO's OTA TLVs to p[*used..cap): nothing with caps 0. False, with *used where it was, when they do not
 * fit. */
bool devui_fw_hello_put(const devui_fw_hello_t *h, uint8_t *p, size_t cap, size_t *used);

/* A FW_OFFER the receiver took (§13m.2): its TLVs, read. */
typedef struct {
    uint32_t release;
    uint8_t mode;
    uint32_t size;
    uint8_t sha256[32];
    uint32_t security_version;
    uint8_t key_id[8];
    uint8_t version_len;
    char version[DEVUI_FW_VERSION_MAX + 1]; /* NUL-terminated */
    const uint8_t *url;                     /* into the payload: valid during the call only; NULL in the channel mode */
    uint16_t url_len;
    /* the attachments (SDK 1.7.0): the FW_ATTACH's value, into the payload (valid during the call only), read by
     * devui_fw_attach_read; NULL with none. n_attach: how many (0 to DEVUI_FW_ATTACH_MAX) */
    const uint8_t *attach;
    uint16_t attach_len;
    uint8_t n_attach;
} devui_fw_offer_t;

/* One attachment of the offer (FW_ATTACH, §13m.2): what the wire says of it, checked against its signed header
 * (firmware-1.md §10.4). */
typedef struct {
    uint8_t name_len;
    char name[DEVUI_FW_ATTACH_NAME_MAX + 1];  /* [a-z0-9_], a letter first; NUL-terminated */
    uint8_t version_len;
    char version[DEVUI_FW_VERSION_MAX + 1];   /* NUL-terminated */
    uint32_t size;
    uint8_t sha256[32];
    const uint8_t *url;                       /* into the value read */
    uint16_t url_len;
} devui_fw_attach_t;

/* An attachment's name (firmware-1.md §10.2): 1 to 12 of [a-z0-9_], the first a letter. */
bool devui_fw_attach_name_ok(const uint8_t *name, size_t len);
/* Reads an FW_ATTACH's value (§13m.2): true with *n entries in out (NULL: only checks), false out of its form (n of 1
 * to 4, each entry whole, its name valid and once, its version of 1 to 32 B with no 0, its size not 0, its url of 9 to
 * 2,048 B of 0x21 to 0x7E beginning with https://, and nothing after the last): the receiver's 4400. */
bool devui_fw_attach_read(const uint8_t *value, size_t len, devui_fw_attach_t *out, uint8_t *n);

/* Reads a FW_OFFER's payload that the receiver accepted (the rules of §13m.2 are the receiver's): false when one of its
 * seven TLVs is missing (a payload the receiver did not check). */
bool devui_fw_offer_read(const uint8_t *payload, size_t len, devui_fw_offer_t *out);

/* A FW_STATUS to send (§13m.3). The state's TLV goes with its state (reason with 2, progress with 3, error with 6 and 7
 * when not 0); detail when has_detail; retry_after_ms with the reason 9 when not 0; text (up to 128 B) when not NULL. */
typedef struct {
    uint32_t release;
    uint8_t state;
    uint8_t reason;
    uint8_t progress;
    uint8_t error;
    bool has_detail;
    uint32_t detail;
    uint32_t retry_after_ms;
    const char *text;
} devui_fw_status_t;

/* The payload of a FW_STATUS into out (cap bytes): its length, or 0 when it does not fit. */
size_t devui_fw_status_payload(const devui_fw_status_t *s, uint8_t *out, size_t cap);
/* The payload of a FW_WANT (§13m.4): 21 B, or 0 when cap is smaller. */
size_t devui_fw_want_payload(uint32_t release, uint32_t offset, uint32_t credit, uint8_t *out, size_t cap);

/* --- the envelope (firmware-1.md) --------------------------------------------------------------------------------- */

typedef struct {
    uint8_t format;
    uint8_t version_len;
    uint16_t header_len;
    uint16_t chip;
    uint16_t flags;
    uint32_t security_version;
    uint32_t release;
    uint32_t image_size;
    uint8_t image_sha256[32];
    uint8_t key_id[8];
    char version[DEVUI_FW_VERSION_MAX + 1]; /* NUL-terminated */
    uint8_t signature[64];
} devui_fw_header_t;

/* Step 1 of §5, the form: the magic, the format 1, the header_len 160, the flags 0, the version_len of 1 to 32 with a
 * version with no 0 inside and only 0 after, a release not 0, an image_size of at least 24. 0, with out filled, or
 * DEVUI_FW_E_HEADER. */
uint8_t devui_fw_header_read(const uint8_t raw[DEVUI_FW_HEADER_LEN], devui_fw_header_t *out);
/* The 96 B of the fields of a header (the inverse of the read, signature aside): what the cloud signs (§4). */
void devui_fw_header_fields(const devui_fw_header_t *h, uint8_t out[DEVUI_FW_SIGNED_LEN]);
/* The message signed (§4): "devui.1/firmware\0" (17 B) || the 96 B of the fields; out holds 113 B. */
#define DEVUI_FW_SIGNED_MSG_LEN 113u
void devui_fw_signed_message(const uint8_t raw[DEVUI_FW_HEADER_LEN], uint8_t out[DEVUI_FW_SIGNED_MSG_LEN]);
/* The key's fingerprint (§4): the first 8 bytes of the SHA-256 of its 32 B, by the HAL. DEVUI_OK or DEVUI_ERR. */
int devui_fw_key_id(const devui_crypto_t *crypto, const uint8_t pub[32], uint8_t out[8]);
/* The verification of §4: the key canonical (y < p) and of no small order (the list of libsodium's
 * ge25519_has_small_order, the sign bit aside), the R canonical, S < L, then the HAL's ed25519_verify for the equation.
 * False with no ed25519_verify in the HAL. */
bool devui_fw_ed25519_verify(const devui_crypto_t *crypto, const uint8_t pub[32], const uint8_t *msg, size_t len,
                             const uint8_t sig[64]);

/* What the board checks a header against (§5). */
typedef struct {
    const uint8_t (*keys)[32]; /* the firmware's ring: 1 to DEVUI_FW_KEYS_MAX public keys */
    uint8_t n_keys;
    uint16_t chip;      /* the esp_chip_id_t of the board, or DEVUI_FW_CHIP_ESP8266 */
    uint32_t floor;     /* the floor of security_version */
    uint32_t space;     /* FW_SPACE */
    const devui_fw_offer_t *offer; /* the FW_OFFER accepted (its url is not used) */
    bool rev_known;     /* the board knows its chip's revision: step 9 checks the image's range (1.4.0) */
    uint16_t rev;       /* the chip's revision, major * 100 + minor (the IDF's efuse_hal_chip_revision) */
} devui_fw_board_t;

/* Steps 1 to 9 of §5 over the header and the image's first DEVUI_FW_PEEK bytes, in their order, up to the first defect:
 * 0 (out filled, *key the index in the ring), or its FW_ERROR (cabecalho, chave, assinatura, chip, rebaixamento, oferta,
 * tamanho, imagem, and chip again for a revision out of the image's range). */
uint8_t devui_fw_check(const devui_crypto_t *crypto, const devui_fw_board_t *b, const uint8_t raw[DEVUI_FW_HEADER_LEN],
                       const uint8_t peek[DEVUI_FW_PEEK], devui_fw_header_t *out, uint8_t *key);

/* The slot the image goes to, and the stream's hash. begin opens it for image_size bytes (the inactive partition;
 * esp_ota_begin), write appends (esp_ota_write): 0, or the platform's code (the pipe fails with flash, 13, and that code
 * in its detail). The hash is one SHA-256 at a time. */
typedef struct {
    int32_t (*begin)(void *ctx, uint32_t image_size);
    int32_t (*write)(void *ctx, const uint8_t *data, size_t n);
    void (*hash_begin)(void *ctx);
    void (*hash_update)(void *ctx, const uint8_t *data, size_t n);
    void (*hash_end)(void *ctx, uint8_t out[32]);
    void *ctx;
} devui_fw_sink_t;

/* The artifact as it comes (firmware-1.md §5 and §6), in pieces of any size: the header and the image's first 24 B are
 * kept until the checks of §5 pass, and nothing is written before; then each byte of the image goes to the stream's
 * SHA-256 and to the slot. One byte past the image_size is tamanho at once. */
typedef struct {
    const devui_crypto_t *crypto;
    devui_fw_board_t board;
    devui_fw_sink_t sink;
    uint8_t head[DEVUI_FW_HEADER_LEN + DEVUI_FW_PEEK]; /* the header (kept, for the verification after the end) */
    size_t have;          /* bytes of head filled */
    bool writing;         /* the checks passed and the slot is open: the first byte was written */
    bool hashing;         /* the stream's SHA-256 is open (hash_begin with no hash_end yet): devui_fw_pipe_abort */
    uint32_t written;     /* image bytes accepted */
    uint64_t received;    /* artifact bytes taken */
    devui_fw_header_t hdr;
    uint8_t key;          /* the index of the key in the ring */
    uint8_t error;        /* the first defect (FW_ERROR), 0 none */
    bool refused;         /* the defect came before the first write (§5) */
    int32_t detail;       /* the platform's code of a flash error; the board's revision of a chip error (step 9) */
} devui_fw_pipe_t;

void devui_fw_pipe_init(devui_fw_pipe_t *p, const devui_crypto_t *crypto, const devui_fw_board_t *board,
                        const devui_fw_sink_t *sink);
/* n more bytes of the artifact: 0, or its error (p->error, p->refused; once set, every call returns it). */
uint8_t devui_fw_pipe_feed(devui_fw_pipe_t *p, const uint8_t *data, size_t n);
/* The artifact ended (§6, "no fim do fluxo"): 0 when it came whole and the stream's SHA-256 is the header's, or the
 * error: tamanho (short: before the header, refused; after, failed), hash. */
uint8_t devui_fw_pipe_finish(devui_fw_pipe_t *p);
/* The download ended before the finish's hash_end (a failure in the middle, the network, a deadline): the stream's
 * SHA-256 still open is closed and its result dropped, so every hash_begin has its hash_end (the ESP32's mbedTLS keeps
 * the SHA engine locked by an open context: one never closed holds it until the next restart). Nothing when none is
 * open. */
void devui_fw_pipe_abort(devui_fw_pipe_t *p);
/* The artifact's whole size once the header was read (160 + image_size), else 0. */
uint64_t devui_fw_pipe_total(const devui_fw_pipe_t *p);

/* --- the attachment (firmware-1.md §10; SDK 1.7.0) ---------------------------------------------------------------- */

#define DEVUI_FW_AX_HEADER_LEN 172u      /* the attachment's header of the format 1, with the signature */
#define DEVUI_FW_AX_SIGNED_LEN 108u      /* its fields, offsets 0 to 107 */
#define DEVUI_FW_AX_SIGNED_MSG_LEN 127u  /* "devui.1/attachment\0" (19 B) || the fields */
/* devui_fw_ax_pipe_feed's answer when the board already has the image (§10.4): the header checked, stop the download,
 * no error */
#define DEVUI_FW_AX_HAVE 0xFFu

typedef struct {
    uint8_t format;
    uint8_t version_len;
    uint16_t header_len;
    uint8_t name_len;
    uint32_t release;
    uint32_t image_size;
    uint8_t image_sha256[32];
    uint8_t key_id[8];
    char name[DEVUI_FW_ATTACH_NAME_MAX + 1]; /* NUL-terminated */
    char version[DEVUI_FW_VERSION_MAX + 1];  /* NUL-terminated */
    uint8_t signature[64];
} devui_fw_ax_header_t;

/* Step 1 of §10.4, the form. 0, with out filled, or DEVUI_FW_E_HEADER. */
uint8_t devui_fw_ax_header_read(const uint8_t raw[DEVUI_FW_AX_HEADER_LEN], devui_fw_ax_header_t *out);
/* The 108 B of the fields (the inverse of the read, signature aside, format and header_len as given): what the cloud
 * signs (§10.3). */
void devui_fw_ax_header_fields(const devui_fw_ax_header_t *h, uint8_t out[DEVUI_FW_AX_SIGNED_LEN]);
/* The message signed (§10.3): "devui.1/attachment\0" || the 108 B of the fields. */
void devui_fw_ax_signed_message(const uint8_t raw[DEVUI_FW_AX_HEADER_LEN], uint8_t out[DEVUI_FW_AX_SIGNED_MSG_LEN]);

/* What the board checks an attachment's header against (§10.4). */
typedef struct {
    const uint8_t (*keys)[32]; /* the firmware's ring */
    uint8_t n_keys;
    uint32_t release;          /* the FW_RELEASE of the offer accepted */
    const devui_fw_attach_t *entry; /* its FW_ATTACH entry */
    uint32_t capacity;         /* the partition's: its size less the 4 KB of the header's sector */
    bool have;                 /* the board already has this image in a partition (§10.4): stop after the header */
} devui_fw_ax_board_t;

/* Steps 1 to 5 of §10.4: 0 (out filled, *key the index in the ring), or its FW_ERROR (cabecalho, chave, assinatura,
 * oferta, tamanho). */
uint8_t devui_fw_ax_check(const devui_crypto_t *crypto, const devui_fw_ax_board_t *b,
                          const uint8_t raw[DEVUI_FW_AX_HEADER_LEN], devui_fw_ax_header_t *out, uint8_t *key);

/* The attachment's artifact as it comes (§10.4, §10.5): the header kept until its checks pass, nothing written before;
 * with b->have, DEVUI_FW_AX_HAVE right after them (nothing is ever written); else each byte of the image to the
 * stream's SHA-256 and to the partition (the sink's begin opens it for image_size bytes). */
typedef struct {
    const devui_crypto_t *crypto;
    devui_fw_ax_board_t board;
    devui_fw_sink_t sink;
    uint8_t head[DEVUI_FW_AX_HEADER_LEN];
    size_t have;          /* bytes of head filled */
    bool writing;
    bool hashing;
    bool done_have;       /* stopped by DEVUI_FW_AX_HAVE */
    uint32_t written;
    devui_fw_ax_header_t hdr;
    uint8_t key;
    uint8_t error;
    bool refused;
    int32_t detail;
} devui_fw_ax_pipe_t;

void devui_fw_ax_pipe_init(devui_fw_ax_pipe_t *p, const devui_crypto_t *crypto, const devui_fw_ax_board_t *board,
                           const devui_fw_sink_t *sink);
/* n more bytes: 0, DEVUI_FW_AX_HAVE (once, then every call returns it), or the error (once set, returned always). */
uint8_t devui_fw_ax_pipe_feed(devui_fw_ax_pipe_t *p, const uint8_t *data, size_t n);
/* The artifact ended: 0 when the image came whole with the header's SHA-256 (or the pipe stopped by HAVE), else the
 * error (tamanho, hash). */
uint8_t devui_fw_ax_pipe_finish(devui_fw_ax_pipe_t *p);
/* As devui_fw_pipe_abort: the stream's SHA-256 left open is closed. */
void devui_fw_ax_pipe_abort(devui_fw_ax_pipe_t *p);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_FW_H */
