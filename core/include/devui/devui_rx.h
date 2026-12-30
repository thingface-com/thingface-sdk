#ifndef DEVUI_RX_H
#define DEVUI_RX_H

/* Receive side of devui.1: validates each frame in the order of spec §3.4, tracks sessions, the id sequence and
 * credits, and reassembles MORE pieces. It never sends anything itself: each call to devui_rx_feed returns one
 * outcome, and the caller sends the ERROR, the emitted frame or the close. The same engine serves the device (the SDK)
 * and the cloud side (used by the conformance tests). */

#include "devui/devui_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The sessions the engine can track (its arrays). A smaller chip may build it lower (the "8266" profile of
 * devui_config.h, 4; the ESP8266 measurement of 17/10): the device then announces at most this many in MAX_SESSIONS,
 * which the cloud honours (spec §7.4). */
#ifndef DEVUI_RX_MAX_SESSIONS
#define DEVUI_RX_MAX_SESSIONS 16u
#endif
/* One reassembly slot per (session, REPLY) key, plus the broadcast session 0. */
#define DEVUI_RX_SLOTS (2u * DEVUI_RX_MAX_SESSIONS + 2u)

typedef enum {
    DEVUI_ROLE_DEVICE = 0, /* receives from the cloud */
    DEVUI_ROLE_CLOUD = 1   /* receives from the device */
} devui_role_t;

typedef enum {
    DEVUI_PHASE_HANDSHAKE = 0, /* before HELLO_ACK */
    DEVUI_PHASE_READY = 1
} devui_phase_t;

typedef enum {
    DEVUI_RX_IGNORE = 0, /* unknown or reserved type; a PAIR with an unknown PAIR_OP (data/len: its payload); or a
                          * TRUST_ORDER after the one of this connection (§13b.2, DP27 (4)) */
    DEVUI_RX_PENDING,    /* a MORE piece was stored */
    DEVUI_RX_DELIVER,    /* a whole DATA message for the app */
    DEVUI_RX_CONTROL,    /* a valid control frame; data/len hold its TLV payload (a TRUST_ORDER's, a CALL's or a
                          * CALL_REPLY's reassembled, with hdr.flags 0) */
    DEVUI_RX_EMIT,       /* the caller must send emit_type with REASON = code on hdr.session: SESSION_CLOSE to a
                          * SESSION_OPEN of a kind other than browser (4400) or above the sessions (4429) */
    DEVUI_RX_ERROR,      /* the caller must send ERROR(code) with hdr.session and hdr.id */
    DEVUI_RX_CLOSE       /* the caller must close the connection with code */
} devui_rx_kind_t;

typedef struct {
    devui_rx_kind_t kind;
    devui_hdr_t hdr;     /* header of the frame; on DELIVER, flags without MORE and the reserved bit */
    const uint8_t *data; /* DELIVER: the message; CONTROL: the TLV payload. Valid until the next feed. */
    size_t len;
    uint8_t emit_type;
    uint16_t code;
} devui_rx_out_t;

typedef struct {
    devui_role_t role;
    uint32_t max_rx_frame; /* biggest frame accepted, header included */
    uint32_t max_rx_msg;   /* biggest reassembled message */
    uint8_t max_sessions;  /* effective sessions; at most DEVUI_RX_MAX_SESSIONS */
    /* The HELLO announced VAULT, bit 6 of OPTIONS (F3 T8.2, P79, spec §13i): E2E is valid in DATA of an open session
     * (not with TEXT or STATE, not on session 0: 4400), and a SESSION_OPEN of an API's or a device's session (kinds 2
     * and 3, whose bits 2 and 3 the HELLO then leaves out) is refused as an unknown kind. False: E2E is 4400, as since
     * the F0. */
    bool vault;
    /* The HELLO announced CONTRACT, bit 10 of OPTIONS (P95): PUBLISH, PUBLISH_ACK and CONTRACT are known, and so is the
     * PUBLISH_QUOTA of the HELLO_ACK. False: unknown types and an unknown TLV, ignored as before the P95. */
    bool contract;
} devui_rx_config_t;

typedef struct {
    bool active;
    bool dead; /* a refused message (4413, or 4400 for a piece whose flags changed): no buffer, only the mark that
                * refuses the rest of it with 4400 until another id takes the key (§7.3, P43) */
    uint16_t session;
    uint8_t reply;
    uint8_t flags;
    uint32_t id;
    uint8_t *buf;
    size_t len;
} devui_rx_slot_t;

typedef struct {
    devui_rx_config_t cfg;
    devui_phase_t phase;
    uint32_t last_id;
    uint8_t n_sessions;
    uint16_t sessions[DEVUI_RX_MAX_SESSIONS];
    uint32_t in_flight[DEVUI_RX_MAX_SESSIONS]; /* cloud: DATA bytes sent to each session, not yet credited */
    uint32_t uplink_in_flight; /* device: DATA and BUNDLE_CHUNK bytes sent on the connection, not yet credited */
    bool bundle_want_open;                     /* cloud: a BUNDLE_WANT is open */
    devui_rx_slot_t slots[DEVUI_RX_SLOTS];
    uint8_t *delivered; /* reassembled message handed out on the last feed; freed on the next one */
    /* device: the TRUST_ORDER in pieces (§13b.2, P55), apart from the slots of DATA: one at a time, up to the lower of
     * DEVUI_TRUST_ORDER_MAX and max_rx_msg, kept only by its next piece (the same type and id, in a row). The same slot
     * takes the pieces of a CALL_REPLY (device, up to max_rx_msg + DEVUI_CALL_REPLY_EXTRA) and of a CALL (cloud, up to
     * DEVUI_CALL_PAYLOAD_MAX), which come in a row too (F3 B18 stage 4, §13f.1, P73): order_type says whose they are */
    bool order_active;
    uint8_t order_type;
    uint32_t order_id;
    uint8_t *order_buf;
    size_t order_len;
    bool order_delivered; /* one TRUST_ORDER went to the handler on this connection (DP27 (4)) */
    /* device: the window of the firmware's channel mode (§13m.4, P87): the last FW_WANT the board sent on this
     * connection (devui_rx_fw_want), the next byte of the artifact it expects and the window's end; fw_open false once
     * the download ended (devui_rx_fw_close) or a piece out of it closed it (fw_broken, devui_rx_fw_take_broken) */
    bool fw_want_sent;
    bool fw_open;
    bool fw_broken;
    uint32_t fw_release;
    uint32_t fw_next;
    uint64_t fw_end;
} devui_rx_t;

/* A message in pieces may be a request of a schema (contrato-2.md, §4), and have a password: nothing that held a piece of it stays
 * as it was. For the two that put messages together, devui_rx.c and devui_local.c, with the message's flags and msg[0..len) what
 * there is of it: `n` bytes more, its end, and the piece p[0..n) that is in msg now. With the "8266" profile there is none of
 * this: a frame there holds the longest request. */
#if defined(DEVUI_PROFILE_8266) && DEVUI_PROFILE_8266
#define DEVUI_RX_SECRETS 0
#else
#define DEVUI_RX_SECRETS 1
uint8_t *devui_rx_grow(uint8_t flags, uint8_t *msg, size_t len, size_t n);
void devui_rx_free(uint8_t flags, uint8_t *msg, size_t len);
bool devui_rx_took(uint8_t flags, const uint8_t *msg, size_t len, const uint8_t *p, size_t n);
/* NULL until a schema is in use (devui_conn_thing.c), and an application's messages are what they were. Then: whether msg is a
 * request, and if so p[0..n) is zeroed. */
extern bool (*devui_rx_secret)(uint8_t flags, const uint8_t *msg, size_t len, const uint8_t *p, size_t n);
#endif

/* Defaults of spec §7.4 for the role. */
void devui_rx_config_default(devui_rx_config_t *cfg, devui_role_t role);

void devui_rx_init(devui_rx_t *rx, const devui_rx_config_t *cfg);
/* Frees reassembly buffers. The engine can be reused after devui_rx_init. */
void devui_rx_deinit(devui_rx_t *rx);

void devui_rx_set_phase(devui_rx_t *rx, devui_phase_t phase);
/* Marks a session open (the cloud opening it, or a test fixture). Returns false if full, invalid or already open. */
bool devui_rx_open_session(devui_rx_t *rx, uint16_t session);
bool devui_rx_session_is_open(const devui_rx_t *rx, uint16_t session);
/* Marks a session closed, as a SESSION_CLOSE received would, with the pieces it was putting together: the device's own
 * close (devui_conn_session_close). Nothing when it is not open. */
void devui_rx_close_session(devui_rx_t *rx, uint16_t session);
/* Payload bytes sent, to check the other side's CREDIT against (spec §8): on the cloud, DATA to a session; on the
 * device, DATA and BUNDLE_CHUNK on the connection (the uplink window is the connection's; session is not used). */
void devui_rx_note_sent(devui_rx_t *rx, uint16_t session, uint32_t bytes);
/* Cloud: opens or closes the bundle upload window. */
void devui_rx_set_bundle_want(devui_rx_t *rx, bool open);
/* Device: the FW_WANT the board sends (§13m.4, P87), which replaces the window of the one before: [offset, offset +
 * credit) of the artifact of release. A FW_CHUNK is then accepted (DEVUI_RX_CONTROL, data/len: its whole payload) only
 * at the next byte expected and inside the window; one of another release, or with the window closed, is ignored; out
 * of the window, 4400, which closes it and sets the mark devui_rx_fw_take_broken reads (once). */
void devui_rx_fw_want(devui_rx_t *rx, uint32_t release, uint32_t offset, uint32_t credit);
/* Device: the download ended, failed or was aborted: the pieces still on the way are ignored. */
void devui_rx_fw_close(devui_rx_t *rx);
/* Device: true once after a FW_CHUNK out of the window closed it (the caller ends the download, error 15). */
bool devui_rx_fw_take_broken(devui_rx_t *rx);

/* The reassembly's memory (spec §7.3): a message in more than one frame is copied, piece by piece, into a buffer of the
 * heap, the only memory the core takes. From the C library by default. A port with an allocator of its own builds the
 * core with DEVUI_PORT_ALLOC defined and provides these two, with the meaning of realloc and free (NULL included): the
 * ESP-IDF component takes them by capabilities, as its other buffers (scope §17). */
#ifdef DEVUI_PORT_ALLOC
void *devui_port_realloc(void *p, size_t n);
void devui_port_free(void *p);
#endif

/* Processes one whole WebSocket message. */
void devui_rx_feed(devui_rx_t *rx, const uint8_t *buf, size_t len, devui_rx_out_t *out);
/* A message the caller handles without feeding it (the CLOCK, a DATA dropped as too old) still comes between the pieces
 * of a TRUST_ORDER or of a CALL_REPLY: this drops the partial, as devui_rx_feed does with any message that is not its
 * next piece (§13b.2, §13f.1). */
void devui_rx_drop_order(devui_rx_t *rx);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_RX_H */
