#ifndef DEVUI_OTA_ENGINE_H
#define DEVUI_OTA_ENGINE_H

/* The firmware update's engine (T39.1 to T39.4 of the OTA, P87; spec §13m, firmware-1.md), portable: what the board
 * does with a FW_OFFER (accepts, defers or refuses, by the reasons of §13m.3 in their order), how the bytes come (the
 * URL mode, pushed by the port's HTTPS download through devui_ota_feed; the channel mode, by the FW_WANT/FW_CHUNK of the
 * connection), the envelope's checks before the first write (devui_fw_pipe_t), the checks after the end (the slot read
 * again and its SHA-256, the Ed25519 once more) before the promotion, the FW_STATUS of each step (the progress paced:
 * 10 points or 5 s, at most one a second, inside the quota), the brake (the mark ota_em_curso; three failures in a row,
 * whatever failed: the network, the HTTP, a deadline and the image alike (D-OTA23), or one reversion suspend the
 * release), the confirmation after the restart (connected, HELLO_ACK, 60 s, is_healthy)
 * and the reversion seen at the boot, told by the FW_LAST of every HELLO. The platform (the partition, the HTTPS, the
 * restart) is the port's (devui_ota_port_t); the ESP-IDF's is ports/esp-idf/devui_ota. Wired to the connection by
 * devui_conn_config_t.fw (devui_ota_conn_hooks). */

#include "devui/devui_conn.h"
#include "devui/devui_fw.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What the engine keeps in the HAL's storage (the NVS namespace devui on the ESP-IDF; the SDK's sector of the flash on
 * the ESP8266, which maps each to a tag of its own). Every one is under DEVUI_STORE_FW_PREFIX, which the factory reset
 * keeps (devui_reset_keeps_key): the image does not change with a reset, and the floor must never go back. The keys fit
 * the NVS's 15 characters; a record with release 0 is "none" (the storage has no erase). */
#define DEVUI_OTA_KEY_FLOOR "devui.fw_floor" /* u32: the highest security_version applied (raised at aplicada only) */
#define DEVUI_OTA_KEY_RUN "devui.fw_run"     /* u32 release || 32 B identity of its image: the release confirmed */
#define DEVUI_OTA_KEY_LAST "devui.fw_last"   /* 6 B FW_LAST || u8 owed */
#define DEVUI_OTA_KEY_BRAKE "devui.fw_brake" /* u32 release || u8 failures in a row || u8 suspended */
#define DEVUI_OTA_KEY_DOING "devui.fw_doing" /* u32 release: the mark ota_em_curso (lesson 6) */
#define DEVUI_OTA_KEY_PEND "devui.fw_pend"   /* u32 release || u32 security_version || 32 B identity: promoted */
#define DEVUI_OTA_KEY_NORB "devui.fw_norb"   /* u8: an OTA's image booted NEW, so this bootloader has no rollback */
/* the floor's ring (1.19.0): u32 floor || u8 n || 4 x 8 B key id. Written at aplicada, with the ring of the image that
 * confirmed; it holds only while its floor is fw_floor. At the boot, a firmware that carries none of its keys is
 * another product's (flashed by cable): the floor goes back to 0. A board with no record (the floor raised before the
 * 1.19.0) keeps its floor only through an update waiting for its confirmation, which gives it the record; at any other
 * boot the firmware came by cable, and the floor goes back to 0 too (1.25.0). A record apart from fw_floor, so the
 * firmware before reads fw_floor as it always did */
#define DEVUI_OTA_KEY_FLRING "devui.fw_flring"
/* the attachments (1.7.0; firmware-1.md §10.6), only with the attachments on: u32 release || u8 n || 4 x (u8 name_len ||
 * 12 B name || u8 version_len || 32 B version || u32 size || 32 B sha256 || u32 release), of the release promoted, of
 * the one confirmed and (1.8.0) of the one confirmed before it. The 1.7.x's shorter record (no version, size or
 * release) is still read: its version empty, its size 0 */
#define DEVUI_OTA_KEY_AXPEND "devui.fw_axpend"
#define DEVUI_OTA_KEY_AXRUN "devui.fw_axrun"
#define DEVUI_OTA_KEY_AXPREV "devui.fw_axprev"
/* their lengths */
#define DEVUI_OTA_LEN_FLOOR 4u
#define DEVUI_OTA_LEN_RUN 36u
#define DEVUI_OTA_LEN_LAST 7u
#define DEVUI_OTA_LEN_BRAKE 6u
#define DEVUI_OTA_LEN_DOING 4u
#define DEVUI_OTA_LEN_PEND 40u
#define DEVUI_OTA_LEN_NORB 1u
#define DEVUI_OTA_LEN_FLRING (5u + DEVUI_FW_KEYS_MAX * 8u)
#define DEVUI_OTA_LEN_AX_ENTRY (1u + DEVUI_FW_ATTACH_NAME_MAX + 1u + DEVUI_FW_VERSION_MAX + 4u + 32u + 4u)
#define DEVUI_OTA_LEN_AX (5u + DEVUI_FW_ATTACH_MAX * DEVUI_OTA_LEN_AX_ENTRY)

/* on_offer's answers (D-OTA4) */
#define DEVUI_OTA_ACCEPT 0
#define DEVUI_OTA_DEFER 1  /* adiada: the reason 9, with *retry_after_ms when the app set it */
#define DEVUI_OTA_REFUSE 2 /* app: the reason 8 */
/* on_ready's answers (D-OTA4): restart now, or the app calls devui_ota_restart later */
#define DEVUI_OTA_RESTART_NOW 0
#define DEVUI_OTA_RESTART_LATER 1

/* The platform's state, read at each HELLO and at each offer. */
typedef struct {
    bool rollback;       /* the bootloader goes back by itself to the image before (BOOTLOADER_APP_ROLLBACK_ENABLE) */
    bool pending_verify; /* the image running came by OTA and is not confirmed (ESP_OTA_IMG_PENDING_VERIFY) */
    bool new_unverified; /* the image running is still NEW: booted with no bootloader rollback to mark it pending */
    bool valid;          /* the image running is marked valid (ESP_OTA_IMG_VALID): confirmed, by the SDK or by the app
                          * itself; the SDK never reverts it (1.3.0). False where the platform cannot tell */
    bool promoted;       /* the boot partition is not the one running: an image waits for the restart */
    uint32_t space;      /* the bytes of image the inactive slot holds; 0: no slot (no OTA partitions) */
    char partition[DEVUI_FW_PARTITION_MAX + 1]; /* the label of the partition running; "": none */
} devui_ota_platform_t;

/* The port. Each int32_t is 0 or the platform's code (an esp_err_t), which goes in the FW_DETAIL. One OTA at a time:
 * begin opens the inactive slot (esp_ota_begin with OTA_WITH_SEQUENTIAL_WRITES), write appends (yielding the core every
 * 32 KB), end closes and validates (esp_ota_end: imagem when it refuses), abort drops it (also after end, when a check
 * after it failed and the image was not promoted: the ESP8266's Updater holds the image until its own end, which would
 * stage it), read reads the slot back, set_boot promotes it (esp_ota_set_boot_partition; the ESP8266's Update.end).
 * mark_valid confirms the image running
 * (esp_ota_mark_app_valid_cancel_rollback); revert goes back to the image before and restarts (returns only when it
 * could not); restart restarts. running_id and slot_id: an identity of the image running and of the slot just written
 * (the image's own SHA-256), so a board flashed by cable after an OTA is told apart (lesson 9); running_id is asked at
 * the init only when a release was promoted or confirmed before (it may read the whole image). url_start starts the
 * HTTPS download of the URL mode (the bytes come by devui_ota_feed from the port's task, the end by devui_ota_url_end);
 * url_stop is never called from inside them. url_busy (optional): the download task of an OTA that already ended is
 * still closing (its TLS, its client), so url_start would refuse a new one now; an offer of the URL mode then gets
 * recusou ocupado, which the cloud offers again (§13m.3), instead of an aceitou that fails as memoria. mark_valid that
 * fails is tried once more; failing again, the confirmation is falhou flash (13) and the bootloader decides at the next
 * boot. hash_*: one SHA-256 at a time. lock/unlock: the engine's state between the SDK's task and the download's (NULL
 * both: one thread, the tests). yield (optional, 1.3.0) gives the core to the other tasks (vTaskDelay(1)): the engine
 * calls it between the passes over the image at the promotion (the end, the read back, the set_boot) and every 32 KB
 * of the read back, so an image of megabytes (the P4's 4.3 MB) never holds the core up to the task watchdog; NULL: one
 * thread, the tests. read_sha256 (optional, 1.3.0): the SHA-256 of the first size bytes of the slot just written, read
 * in blocks of 4 KB or more and yielding the core every 32 KB, 0 or the platform's code; NULL: the engine reads it by
 * read, 256 B at a time. */
typedef struct {
    void (*state)(void *ctx, devui_ota_platform_t *out);
    int32_t (*begin)(void *ctx, uint32_t image_size);
    int32_t (*write)(void *ctx, const uint8_t *data, size_t n);
    int32_t (*end)(void *ctx);
    void (*abort)(void *ctx);
    int32_t (*read)(void *ctx, uint32_t offset, uint8_t *buf, size_t n);
    int32_t (*set_boot)(void *ctx);
    int32_t (*mark_valid)(void *ctx);
    int32_t (*revert)(void *ctx);
    void (*restart)(void *ctx);
    bool (*running_id)(void *ctx, uint8_t out[32]);
    bool (*slot_id)(void *ctx, uint8_t out[32]);
    int32_t (*url_start)(void *ctx, const char *url, size_t len);
    void (*url_stop)(void *ctx);
    bool (*url_busy)(void *ctx);
    void (*hash_begin)(void *ctx);
    void (*hash_update)(void *ctx, const uint8_t *data, size_t n);
    void (*hash_end)(void *ctx, uint8_t out[32]);
    void (*lock)(void *ctx);
    void (*unlock)(void *ctx);
    void (*yield)(void *ctx);
    int32_t (*read_sha256)(void *ctx, uint32_t size, uint8_t out[32]);
    void *ctx;
    /* The attachments (1.7.0; firmware-1.md §10.6): all five or none (none: FW_CAP_ATTACH off), and url_busy with
     * them (the next artifact's download starts only once the task of the one before has closed). ax_slot: the partition
     * `slot` (0 or 1) of the attachment `name`: 0 with *capacity (its size less the 4 KB of the header's sector) and the
     * DEVUI_FW_AX_HEADER_LEN bytes at the start of its last sector, or the platform's code when there is none. Slot 0 is
     * <name>_0 or, with no such partition, <name>; slot 1 is <name>_1. ax_begin opens one for size bytes: it erases the
     * header's sector first (the partition is then empty), then what the image takes, sector by sector as the bytes come
     * or at once, yielding the core; ax_write appends; ax_read_sha256 the SHA-256 of the first size bytes of the
     * partition opened, read in blocks and yielding the core; ax_commit writes the header at the start of its last
     * sector, the last write. One at a time, never with the slot's begin. */
    int32_t (*ax_slot)(void *ctx, const char *name, uint8_t slot, uint32_t *capacity, uint8_t *header);
    int32_t (*ax_begin)(void *ctx, const char *name, uint8_t slot, uint32_t size);
    int32_t (*ax_write)(void *ctx, const uint8_t *data, size_t n);
    int32_t (*ax_read_sha256)(void *ctx, uint32_t size, uint8_t out[32]);
    int32_t (*ax_commit)(void *ctx, const uint8_t *header);
    /* optional: whether the partitions (name_a, slot_a) and (name_b, slot_b) are the same one (c6 slot 1 and c6_1 slot
     * 0 are): two attachments of an offer in one partition are refused (espaco); NULL: never the same */
    bool (*ax_same)(void *ctx, const char *name_a, uint8_t slot_a, const char *name_b, uint8_t slot_b);
} devui_ota_port_t;

/* An attachment as the app sees it (1.8.0): of an offer (ax_have), of the download (ax_begin, from its signed header) or
 * of a release's record (devui_ota_attachment_info). sha256 is the SHA-256 of the image as published (the whole file),
 * size its bytes; release the release whose signed header brought it. */
typedef struct {
    char name[DEVUI_FW_ATTACH_NAME_MAX + 1];  /* NUL-terminated */
    char version[DEVUI_FW_VERSION_MAX + 1];   /* NUL-terminated */
    uint32_t size;
    uint8_t sha256[32];
    uint32_t release;
} devui_ota_ax_info_t;

/* The app's hooks (D-OTA4, D-OTA5), each optional, called from the SDK's task. on_offer: the offer as the wire said it
 * (to decide before downloading; the board checks it against the signed header anyway); NULL accepts. on_ready: the
 * image was verified and promoted; NULL restarts by itself (a board with no screen has no one to press). is_healthy:
 * the app's conditions to keep the new image, asked 60 s after the HELLO_ACK of the image's first connection; NULL:
 * healthy. */
typedef struct {
    int (*on_offer)(void *ctx, const devui_fw_offer_t *offer, uint32_t *retry_after_ms);
    int (*on_ready)(void *ctx, uint32_t release);
    bool (*is_healthy)(void *ctx);
    void *ctx;
    /* The attachments handed to the app (1.8.0; docs/ota.md, "O anexo entregue ao app"): an attachment whose name
     * ax_capacity answers with more than 0 goes to the app as it comes, never to a partition (the coprocessor's
     * firmware written straight into the coprocessor, with nothing kept in this chip's flash). ax_capacity, ax_begin,
     * ax_write and ax_end all four or none; ax_have optional (NULL: never already there).
     * - ax_capacity (the SDK's task, at the offer): the most bytes the app takes for `name`; 0: not the app's (a
     *   partition's, as in the 1.7.0, or espaco with none). An image larger than it: espaco.
     * - ax_have (the SDK's task, at the offer): the destination already holds this image (name, size and sha256 as
     *   the offer says; its signed header still comes and is checked before the download stops, as with a partition).
     * - ax_begin (the download's task): an image of a->size bytes comes, its signed header already checked (a's fields
     *   from it). Always from the offset 0: an attempt cut in the middle starts again from ax_begin. After a restart
     *   in the middle of a download no ax_end comes: an ax_begin may find the destination's last session still open
     *   (drop it and start again).
     * - ax_write (the download's task): the next n bytes, at `offset` (always the bytes taken so far: never a gap or a
     *   repeat). It may block (a slow destination): the SDK waits as long as it takes, with no limit of its own, so
     *   bound it in the app (the ESP-Hosted's RPC gives up by itself); the HTTP's 30 s with no byte count only once the
     *   reading goes on.
     * - ax_end (the download's task, or the SDK's on a failure): ok true, the image ended whole and its SHA-256 and the
     *   signature were checked: the destination keeps it (an answer other than 0 fails the release: flash, the answer
     *   in the FW_DETAIL); ok false: the attempt was given up (the network, the hash, a failure elsewhere), drop it.
     *   Every ax_begin that answered 0 has exactly one ax_end, unless the board restarts first.
     * Each answer other than 0 fails the release (flash, the answer in the FW_DETAIL), the TEXT naming the attachment.
     * The record of the release promoted keeps the attachment only after its ax_end(true) answered 0, or when
     *   ax_have said the destination already holds it. */
    uint32_t (*ax_capacity)(void *ctx, const char *name);
    bool (*ax_have)(void *ctx, const devui_ota_ax_info_t *a);
    int32_t (*ax_begin)(void *ctx, const devui_ota_ax_info_t *a);
    int32_t (*ax_write)(void *ctx, uint32_t offset, const uint8_t *data, size_t n);
    int32_t (*ax_end)(void *ctx, bool ok);
} devui_ota_hooks_t;

typedef struct {
    const uint8_t (*keys)[32]; /* the firmware's Ed25519 keys (D-OTA10), the ring's order, 1 to DEVUI_FW_KEYS_MAX */
    uint8_t n_keys;
    uint16_t chip;             /* the esp_chip_id_t of the board (firmware-1.md §3.1) */
    bool chip_rev_known;       /* chip_rev holds the board's revision (1.4.0): an image whose range of revisions does
                                * not hold it is refused before the first byte written (chip, 7, the revision in the
                                * FW_DETAIL), not after the whole download in the esp_ota_end */
    uint16_t chip_rev;         /* major * 100 + minor, the IDF's efuse_hal_chip_revision() */
    uint32_t modes;            /* DEVUI_FW_CAP_URL and/or DEVUI_FW_CAP_CHANNEL */
    uint32_t confirm_ms;       /* up after the HELLO_ACK before is_healthy; 0: 60 s (D-OTA5) */
    uint32_t confirm_deadline_ms; /* from the boot, the most the new image waits to reconnect (its first HELLO_ACK)
                                   * before the SDK reverts; 0: 10 min (D-OTA22; the ESP-IDF's port passes
                                   * CONFIG_DEVUI_OTA_CONFIRM_DEADLINE_S). Reconnected within it, the confirm_ms and
                                   * is_healthy go on to their end even past it, up to confirm_cap_ms more */
    uint32_t confirm_cap_ms;   /* the safety cap past the deadline for an image that reconnected in time but never
                                * completes its confirmation (the connection drops before each confirm_ms, so the
                                * count starts again): reverted at deadline + this; 0: 5 min, or confirm_ms + 1 min
                                * when that is longer */
    uint32_t stall_ms;         /* the channel mode, connected, with no new byte this long (0: 30 s): the connection is
                                * dropped and the next one resumes (1.23.0); after DEVUI_OTA_STALL_DROPS drops in a row
                                * with no byte between them, the next stall is the prazo (falhou 3) */
    uint32_t window;           /* the channel's credit; 0: 4 pieces of the MAX_RX_FRAME less 16 (4,032 B with 1,024) */
    uint32_t restart_delay_ms; /* after the pronta with no on_ready (or RESTART_NOW); 0: 2 s */
    /* The platform has no image to go back to (the ESP8266: the eboot copies the new image over the old one, §5
     * "ESP8266" of the proposal). The new image is aplicada at its first HELLO_ACK (spec §13m.3), with no is_healthy,
     * no 60 s and no deadline, since the SDK could not revert it; and the image before running again after a promotion
     * means the copy never happened (the eboot's command lost with the power before the restart): falhou, interrompido,
     * one failure of the brake, not a reversion. */
    bool no_way_back;
    /* The attachments (1.7.0): where the URLs of an offer with attachments wait for their downloads (the attachments'
     * and the app's), at least DEVUI_OTA_URL_BUF_MIN bytes; NULL: no attachments (FW_CAP_ATTACH off, an offer with them
     * refused as espaco). Must outlive the engine. */
    uint8_t *url_buf;
    size_t url_buf_len;
} devui_ota_config_t;

#define DEVUI_OTA_URL_BUF_MIN 1024u

/* The channel mode's stall (1.23.0): this many drops of the connection in a row, with no byte between them, before
 * the next stall fails the download (prazo). With the 30 s, about 2 min of silence plus the reconnections; a stall
 * after a byte starts the count again */
#define DEVUI_OTA_STALL_DROPS 3u

typedef enum {
    DEVUI_OTA_IDLE = 0,
    DEVUI_OTA_DOWNLOADING, /* aceitou: the bytes come; the slot is the OTA's */
    DEVUI_OTA_PROMOTED,    /* pronta: verified and promoted, the restart is missing */
    DEVUI_OTA_CONFIRMING   /* the new image runs and waits for its confirmation */
} devui_ota_phase_t;

/* Where the update is, for the app's screen (1.2.0): the phase and, while DOWNLOADING, the artifact's bytes taken out of
 * its size, the same count whose percentage goes to the cloud in the FW_STATUS. total is the artifact's size (the 160 B
 * header + image_size), and with attachments (1.7.0) the sum of all the release's artifacts (each attachment's 172 B
 * header + its image, the one the board already had counted whole): the offer's until the signed header is read, then
 * the header's; percent is received * 100 /
 * total, 100 once every byte came (the slot is then checked again before the promotion, still DOWNLOADING). PROMOTED:
 * percent 100, received and total the bytes taken. CONFIRMING (the new image, after the restart): percent 100, received
 * and total 0 (the count is not kept). IDLE: all 0, also after a failure. */
typedef struct {
    devui_ota_phase_t phase;
    uint32_t release;  /* the release taken (DOWNLOADING, PROMOTED) or waiting for its confirmation; 0: none */
    uint32_t received; /* artifact bytes taken */
    uint32_t total;    /* the artifact's size; 0: not known */
    uint8_t percent;   /* 0 to 100 */
} devui_ota_progress_t;

#define DEVUI_OTA_QUEUE 4u

typedef struct {
    devui_fw_status_t s;
    bool owed; /* it is the FW_LAST owed since the boot: sent, the mark goes */
} devui_ota_item_t;

/* An attachment of the download (1.7.0): its FW_ATTACH entry (the url NULL: it waits in the url_buf at url_at), the
 * partition chosen and whether it already holds the image (firmware-1.md §10.4, §10.6). */
typedef struct {
    devui_fw_attach_t a;
    uint16_t url_at;
    uint8_t slot;
    uint32_t capacity;
    bool have;
    bool dest;                 /* handed to the app (1.8.0), not a partition */
} devui_ota_ax_t;

/* The record of a release's attachments (DEVUI_OTA_KEY_AXPEND, _AXRUN, _AXPREV): release 0 is none. From the 1.8.0 a
 * release that does not bring an attachment the image running has keeps that one (its release the older): the image
 * still expects it. */
typedef struct {
    uint32_t release;
    uint8_t n;
    devui_ota_ax_info_t a[DEVUI_FW_ATTACH_MAX];
} devui_ota_axrec_t;

typedef struct {
    devui_ota_config_t cfg;
    devui_ota_port_t port;
    devui_ota_hooks_t hooks;
    devui_hal_t hal;           /* storage, crypto, clock and log (the transport is the connection's) */
    devui_conn_fw_t conn_hooks;
    devui_conn_t *conn;        /* the connection of the hooks' last call */
    uint8_t key_ids[DEVUI_FW_KEYS_MAX][8];
    devui_ota_phase_t phase;
    bool link_up;
    /* what the storage keeps (namespace devui) */
    uint32_t floor;            /* fw_floor: the highest security_version applied */
    uint32_t run_release;      /* fw_run: the release promoted and confirmed, and its image's identity */
    uint8_t run_id[32];
    bool run_matches;          /* that release is the image running (FW_RELEASE in the HELLO) */
    bool has_last;             /* fw_last: the outcome of the last OTA taken (FW_LAST), and whether it is owed */
    uint8_t last[6];
    bool last_owed;
    uint32_t brake_release;    /* fw_brake: the release of the failures in a row, how many, and the suspension */
    uint8_t brake_fails;
    bool brake_suspended;
    uint32_t pend_release;     /* fw_pend: the release promoted, waiting for its confirmation (0: none) */
    uint32_t pend_secver;
    uint8_t pend_id[32];
    bool no_rollback;          /* fw_norb: an OTA's image booted NEW, so this bootloader has no rollback */
    /* the download */
    devui_fw_offer_t offer;    /* the one accepted (its url NULL) */
    devui_fw_pipe_t pipe;
    devui_fw_board_t board;
    bool ended;                /* the port's end was called (no abort after it) */
    uint64_t received;         /* artifact bytes taken, for the progress */
    uint64_t total;            /* the artifact's size once its header was read (160 + image_size), else 0 */
    uint64_t last_byte_at;
    uint8_t stalls;            /* the channel: drops in a row for a stall, with no byte since (1.23.0) */
    uint32_t ch_next;          /* the channel: the next byte expected, and where the last FW_WANT asked from */
    uint32_t want_at;
    bool want_owed;            /* a FW_WANT to send when it can (resume, or the transport refused it) */
    uint8_t last_pct;
    bool pct_sent;
    uint64_t pct_at;
    /* after */
    bool ready_asked;
    uint64_t restart_at;       /* 0: none */
    uint64_t confirm_at;       /* 0: not counting (offline) */
    bool acked;                /* the new image got a HELLO_ACK within the deadline: from then on, the cap (D-OTA22) */
    uint64_t boot_ms;
    devui_ota_item_t q[DEVUI_OTA_QUEUE];
    uint8_t qn;
    char hello_partition[DEVUI_FW_PARTITION_MAX + 1]; /* the label of the last HELLO's */
    /* the attachments (1.7.0) */
    bool ax_on;                /* the port's ax_* and the url_buf: FW_CAP_ATTACH */
    uint8_t ax_n;              /* of the offer accepted */
    uint8_t stage;             /* of the download: 0 to ax_n - 1 an attachment, ax_n the app */
    bool stage_owed;           /* the next stage's download, to start from the SDK's task (the port's task of the one
                                * before still closes) */
    bool stage_done;           /* the stage under way already ended (a HAVE: the port stops with no url_end) */
    devui_ota_ax_t ax[DEVUI_FW_ATTACH_MAX];
    devui_fw_ax_pipe_t axp;
    uint16_t url_at;           /* the app's URL in the url_buf */
    uint16_t url_len;
    uint64_t ax_total;         /* the attachments' artifacts, in bytes */
    uint64_t before;           /* the artifact bytes of the stages done */
    devui_ota_axrec_t axpend;  /* fw_axpend: the attachments of the release promoted */
    devui_ota_axrec_t axrun;   /* fw_axrun: those of the release confirmed */
    devui_ota_axrec_t axprev;  /* fw_axprev (1.8.0): those of the release confirmed before it */
    bool ax_open;              /* an ax_begin of the app answered 0, its ax_end still owed */
    uint32_t ax_off;           /* the bytes handed to the app's ax_write so far */
    char fail_text[24];        /* the FW_STATUS's TEXT of an attachment's failure ("anexo <name>") */
} devui_ota_t;

/* Reads what the storage keeps and looks at the boot: an OTA interrupted (the mark ota_em_curso: falhou, interrompido),
 * the new image running and waiting for its confirmation, or the image before running again after a promotion (the
 * bootloader reverted: revertida, sem_confirmacao, and the release suspended). DEVUI_OK, or DEVUI_ERR with no keys, no
 * mode, a HAL without sha256 or ed25519_verify, or a port without one of begin, write, end, abort, read, set_boot,
 * mark_valid, revert, restart, state and the hash (and url_start with the URL mode). */
int devui_ota_init(devui_ota_t *e, const devui_hal_t *hal, const devui_ota_config_t *cfg, const devui_ota_port_t *port,
                   const devui_ota_hooks_t *hooks);
/* The connection's hooks (devui_conn_config_t.fw); valid while e lives. */
const devui_conn_fw_t *devui_ota_conn_hooks(devui_ota_t *e);
/* The URL mode: n more bytes of the artifact, from the port's download task. 0 to go on, or the FW_ERROR that ended the
 * download (the port stops reading; the engine already told the cloud). */
uint8_t devui_ota_feed(devui_ota_t *e, const uint8_t *data, size_t n);
/* The URL mode: the download ended. error 0: the server closed the stream (the artifact is checked whole); else
 * DEVUI_FW_E_NET, _HTTP (detail: the status), _TIMEOUT or _MEMORY, detail the platform's code. */
void devui_ota_url_end(devui_ota_t *e, uint8_t error, uint32_t detail);
/* The URL mode: what the response's head says, before the first byte of the body. fetched: what the port's read of the
 * head gave (esp_http_client_fetch_headers: the content length, 0 when chunked, or negative when the head did not
 * come); timed_out: that negative was the platform's timeout; status: the HTTP status read. 0 for a 200; rede (or prazo
 * with timed_out) when the head did not come or brought no status, *detail the platform's code (-fetched); else http,
 * *detail the status (403: the URL expired). Pure. */
uint8_t devui_ota_url_head(int64_t fetched, bool timed_out, int status, uint32_t *detail);
/* The app restarts into the promoted image (after its on_ready said RESTART_LATER): DEVUI_ERR when none waits. */
int devui_ota_restart(devui_ota_t *e);
devui_ota_phase_t devui_ota_phase(const devui_ota_t *e);
/* The progress for the app (devui_ota_progress_t), read under the port's lock: any task may call it, also while the
 * download's task writes. */
void devui_ota_read_progress(devui_ota_t *e, devui_ota_progress_t *out);
/* The HELLO's OTA TLVs as they would go now (the caps from the platform's state and the engine's). */
void devui_ota_hello_state(devui_ota_t *e, devui_fw_hello_t *out);
/* The attachment `name` of the image running (1.7.0; firmware-1.md §10.6), by the record of its release (the one
 * promoted while it waits for its confirmation, else the one confirmed): DEVUI_OK with *slot and *out (the header kept
 * in that partition, its image from the offset 0), or DEVUI_ERR_NOT_FOUND: no attachments here, an image flashed by
 * cable (no release), a release with no such attachment, or no partition holding it any more. From the app's task. */
int devui_ota_attachment_find(devui_ota_t *e, const char *name, uint8_t *slot, devui_fw_ax_header_t *out);
/* The record of the attachment `name` (1.8.0), whether a partition or the app took it. before false: the image running
 * (the release promoted while it waits for its confirmation, else the one confirmed; a release that did not bring it
 * keeps the one before, with its older release). before true: the release confirmed before the image running (while
 * the new one waits, the confirmed one; after, the one before it), the one to go back to; none when that image was
 * flashed by cable. DEVUI_OK with *out, or DEVUI_ERR_NOT_FOUND: no attachments here, an image flashed by cable, no
 * such release, or none of that name. In the record means the app's ax_end(true) answered 0 or its ax_have said it
 * already holds it (or its partition was written and checked; devui_ota_attachment_find also checks the partition
 * still holds it). Any task. */
int devui_ota_attachment_info_of(devui_ota_t *e, const char *name, bool before, devui_ota_ax_info_t *out);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_OTA_ENGINE_H */
