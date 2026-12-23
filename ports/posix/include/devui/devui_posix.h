#ifndef DEVUI_POSIX_H
#define DEVUI_POSIX_H

/* POSIX port of the HAL (T1.5): TLS by OpenSSL, a minimal WebSocket client, P-256 and SHA-256 by OpenSSL, the
 * monotonic clock and storage in memory. One devui_posix_t is one simulated device; many of them run in one thread,
 * driven by devui_posix_poll. Not for production: the nonce of the signature is random, not RFC 6979. */

#include "devui/devui_conn.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct devui_posix devui_posix_t;

typedef struct {
    const char *host;      /* the gateway's name, checked against its certificate and signed in the HELLO */
    const char *address;   /* where to connect (an IP or a name); NULL = host */
    int port;
    const char *roots_pem; /* the trusted roots, active and backup (D6) */
    bool echo;             /* answer each REQUEST with its own payload, and echo plain DATA to its session */
    bool forge_key;        /* control of T6.3: sign the HELLO with another key than the one it announces */
    /* Pairing events (F1 T2.6): the code, the BUTTON, PAIRED, UNPAIRED; NULL = none. */
    void (*on_pair)(devui_posix_t *d, const devui_pair_event_t *e);
    /* The change of owner (F2 T6.2, spec §13b.1): the new generation; NULL = none. */
    void (*on_owner_changed)(devui_posix_t *d, uint32_t owner_gen);
} devui_posix_config_t;

/* Creates one device. seed_key: 32 bytes for a deterministic key (NULL = a random key). */
devui_posix_t *devui_posix_new(const devui_posix_config_t *cfg, const uint8_t *seed_key,
                               const devui_conn_config_t *conn_cfg);
void devui_posix_free(devui_posix_t *d);

devui_conn_t *devui_posix_conn(devui_posix_t *d);
/* The factory reset (spec §6.4): UNPAIR if ready, the close with 1000, and only then the stored data go; the device comes
 * back with the same key and device_id, stopped (devui_conn_start to connect again), and tells the cloud of the reset
 * then, if it has not confirmed it. Another key only with an owner whose generation it never had (devui_reset_begin).
 * DEVUI_OK, or DEVUI_ERR if that key was not made. *sent tells whether UNPAIR went out. */
int devui_posix_factory_reset(devui_posix_t *d, bool *sent);
const char *devui_posix_device_id(devui_posix_t *d);

/* Drives every device for at most wait_ms: reads the sockets, delivers frames, ticks the state machines and sends
 * the keepalive pings. */
void devui_posix_poll(devui_posix_t **devs, size_t n, int wait_ms);

/* Counters of one device. */
typedef struct {
    uint32_t connects;
    uint32_t ready;
    uint32_t data_in;
    uint32_t data_out;
    uint32_t bundle_out; /* bytes of the bundle sent in BUNDLE_CHUNK frames, every connection summed */
} devui_posix_stats_t;

devui_posix_stats_t devui_posix_stats(const devui_posix_t *d);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_POSIX_H */
