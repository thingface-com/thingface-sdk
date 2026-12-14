#ifndef DEVUI_HAL_H
#define DEVUI_HAL_H

/* The five interfaces a port provides to the core (scope §6.2): transport, storage, crypto, clock and log; and, for
 * the app's callbacks only, the threads (devui_sync_t). The core never includes a platform header; everything it
 * needs from the platform comes through here. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Return codes of the HAL calls. */
#define DEVUI_OK 0
#define DEVUI_ERR -1          /* generic failure */
#define DEVUI_ERR_NOT_FOUND -2 /* storage: no such key */
#define DEVUI_ERR_NO_ENTROPY -3 /* crypto: the entropy guard refused (scope §6.12) */
#define DEVUI_ERR_AGAIN -12     /* transport.send: no room now, nothing of the frame taken; try again (see send) */

typedef struct {
    /* Opens one WSS connection to host, subprotocol devui.1, header "Devui-Device: <device_id>". Non-blocking: the
     * port calls devui_conn_on_open or devui_conn_on_closed later. */
    int (*connect)(void *ctx, const char *host, const char *device_id_b32);
    /* Sends one whole binary WebSocket message: DEVUI_OK when the port took it, DEVUI_ERR when the connection failed
     * (the port then reports the close).
     * "Try again" (decision of 18/10, item 6): a port that must not wait for room in the core's call (one thread, as
     * the ESP8266's, where the core runs in the sketch's loop) answers DEVUI_ERR_AGAIN instead, and only when it took
     * nothing of the frame and the connection lives. The core then keeps the frame and sends it again before anything
     * that comes after it, at its next devui_conn_tick (or devui_conn_tx_room, when the port says it has room): the
     * rest of a message in pieces from the piece refused, a bundle chunk from the same offset, a CREDIT with what is
     * pending by then, and every other frame as it was built, each once and in order, with the ids still rising
     * (spec §3.3). While it keeps one, devui_conn_tx_waiting is true, and the port feeds it no frame from the cloud
     * (each may make it answer); a way out that never makes room is the port's to end (its send stall watch), as the
     * wait of a port that blocks. A port that never answers DEVUI_ERR_AGAIN (the ESP-IDF's and the POSIX one wait in
     * their own task) behaves as before it. */
    int (*send)(void *ctx, const uint8_t *frame, size_t len);
    /* Closes with a code of spec §11; the port then calls devui_conn_on_closed. */
    void (*close)(void *ctx, uint16_t code);
    void *ctx;
} devui_transport_t;

typedef struct {
    /* *len is the buffer size on input and the stored size on output. */
    int (*load)(void *ctx, const char *key, void *buf, size_t *len);
    int (*store)(void *ctx, const char *key, const void *buf, size_t len);
    void *ctx;
} devui_storage_t;

typedef struct {
    /* Random bytes from the hardware RNG under the entropy guard of the key (scope §6.12), for the pairing code;
     * DEVUI_ERR_NO_ENTROPY if the guard is not met. */
    int (*random)(void *ctx, uint8_t *out, size_t n);
    /* The common RNG, with no entropy guard: only for the jitter of the retries and of the GOAWAY, never for a secret
     * (decision of 14/10: without the guard, a fixed jitter would bring a fleet back all at once). NULL: the core
     * uses random, and its jitter takes the middle of the range when the guard refuses. */
    int (*random_common)(void *ctx, uint8_t *out, size_t n);
    /* With DEVUI_PGM (devui_config.h: the ESP8266), data may be in the flash: the app's bundle and manifest. */
    int (*sha256)(void *ctx, const uint8_t *data, size_t n, uint8_t out[32]);
    /* The device's P-256 public key, uncompressed (0x04 || X || Y). */
    int (*public_key)(void *ctx, uint8_t out[65]);
    /* ECDSA P-256 over a SHA-256 hash, deterministic nonce (RFC 6979), r || s. */
    int (*sign)(void *ctx, const uint8_t hash[32], uint8_t sig[64]);
    /* ECDSA P-256 verification of a SHA-256 hash, for the trust orders (spec §13b.6, scope §10.5): DEVUI_OK when sig
     * (r || s, 64 B, big-endian; a high s too) verifies with key (65 B, uncompressed); with sig NULL, DEVUI_OK when key
     * is a valid point of the curve. NULL: the port has no handler, and no order is ever accepted. */
    int (*verify)(void *ctx, const uint8_t key[65], const uint8_t hash[32], const uint8_t *sig);
    void *ctx;
    /* The vault mode's primitives (F3 T8.2, P79, spec §13i: Noise_XXpsk3_25519_AESGCM_SHA256), both optional and after
     * ctx, so a port that sets the fields by name, or by position up to ctx, builds as before; with either NULL the
     * vault mode does not start (devui_conn_init refuses a config that asks for it, logged).
     * x25519: X25519 of RFC 7748 §5: scalar (32 B, clamped here as the RFC says) times point (32 B, little-endian u;
     * NULL: the base point, 9), into out (32 B). DEVUI_OK, or DEVUI_ERR (an all-zero result may be refused too). */
    int (*x25519)(void *ctx, const uint8_t scalar[32], const uint8_t *point, uint8_t out[32]);
    /* aead: AES-256-GCM with a 12 B nonce, ad (ad_len bytes, NULL with 0) and a 16 B tag after the text. seal: in (len
     * bytes) into out (len + 16: the cipher, then the tag). Open (seal false): in is cipher || tag (len >= 16) into out
     * (len - 16); DEVUI_ERR when the tag does not verify (out is then undefined: never handed out). out may be in (the
     * same buffer); no other overlap. */
    int (*aead)(void *ctx, bool seal, const uint8_t key[32], const uint8_t nonce[12], const uint8_t *ad, size_t ad_len,
                const uint8_t *in, size_t len, uint8_t *out);
    /* The firmware update's signature (P87, firmware-1.md §4), optional and after aead, as the two above: Ed25519 of
     * RFC 8032, pure (no prehash, no context), the cofactorless equation [S]B = R + [k]A with k = SHA-512(R || A || msg):
     * DEVUI_OK when sig (64 B, R || S) verifies with pub (32 B) over msg (len bytes), DEVUI_ERR otherwise. The core
     * refuses before it what the spec refuses by form (devui_fw_ed25519_verify: a key not canonical or of small order,
     * an R not canonical, S >= L), so the port's library only needs the equation, whichever it is (the choice is the
     * T37.4's measurement; the ESP-IDF port has Monocypher behind it, devui_ota). NULL: no firmware update (devui_ota
     * refuses to start). */
    int (*ed25519_verify)(void *ctx, const uint8_t pub[32], const uint8_t *msg, size_t len, const uint8_t sig[64]);
} devui_crypto_t;

typedef struct {
    /* Monotonic milliseconds; never goes back. */
    uint64_t (*now_ms)(void *ctx);
    void *ctx;
} devui_clock_t;

typedef enum {
    DEVUI_LOG_ERROR = 0,
    DEVUI_LOG_WARN = 1,
    DEVUI_LOG_INFO = 2,
    DEVUI_LOG_DEBUG = 3
} devui_log_level_t;

typedef struct {
    /* Never receives payload, token or query string (scope §10.2). With DEVUI_PGM (devui_config.h: the ESP8266), msg
     * may be in the flash (the core's texts, DEVUI_STR) or in the RAM: read it with the _P functions, which read both. */
    void (*write)(void *ctx, devui_log_level_t level, const char *msg);
    void *ctx;
} devui_log_t;

typedef struct {
    devui_transport_t transport;
    devui_storage_t storage;
    devui_crypto_t crypto;
    devui_clock_t clock;
    devui_log_t log;
} devui_hal_t;

/* Threads, for what the app's tasks share with the SDK's task: the app's callbacks (devui_cb.h). The connection itself
 * runs in one task and never needs it, so it is not part of devui_hal_t.
 * A port of one thread only (the app and the SDK in one loop, no task that swaps a callback while another calls it)
 * leaves the four functions NULL (a zeroed devui_sync_t): no lock, no wait, and a callback swapped from inside a
 * callback still takes effect at the next call (decision of 16/10, item 12a). The four go together: some set and
 * some NULL is refused (devui_sync_valid in devui_cb.h: devui_cb_put stores nothing and returns false, and no callback
 * is called), never a lock by halves. A port with threads sets all four; with them NULL there, a callback could be
 * called with the context of another, or after the swap that took it out returned. */
typedef struct {
    /* A short critical section between threads (a spinlock, a mutex): never recursive, and nothing inside it sleeps
     * or calls out of the core. */
    void (*lock)(void *ctx);
    void (*unlock)(void *ctx);
    /* The calling thread (task): never NULL, the same for its whole life, different from every other live thread. */
    void *(*self)(void *ctx);
    /* Lets the other threads run a moment (a tick); called with the lock released, by a thread that waits. */
    void (*pause)(void *ctx);
    void *ctx;
} devui_sync_t;

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_HAL_H */
