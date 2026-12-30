#ifndef DEVUI_PC_WIRE_H
#define DEVUI_PC_WIRE_H

/* One connection to the gateway: TCP, TLS with the roots given, the WebSocket's opening and its frames. The opening runs in
 * a thread of its own (a name that does not resolve, a server that stalls), so the SDK's thread always answers. */

#include "os.h"

#include <openssl/x509.h>

#define WIRE_MSG_MAX 65600u   /* the largest message taken */
#define WIRE_TCP_MS 15000u    /* the connection, all the addresses of the name */
#define WIRE_OPEN_MS 15000u   /* then the TLS and the upgrade: below the gateway's own deadline (20 s) */
#define WIRE_SEND_MS 10000u   /* a send with no room in the socket this long: the connection is given up */

typedef struct wire wire_t;
typedef enum { WIRE_OPENING = 0, WIRE_UP, WIRE_FAILED } wire_state_t;

/* Starts the opening. roots is taken (freed here). floor: the clock floor, seconds since 1970. told is woken when it
 * ends. NULL: no memory or no thread. */
wire_t *wire_open(const char *host, uint16_t port, const char *device_id, STACK_OF(X509) *roots, int64_t floor,
                  const os_waker_t *told);
wire_state_t wire_state(wire_t *w);
const char *wire_why(const wire_t *w);        /* WIRE_FAILED: the step and the reason, for the log */
bool wire_reached(const wire_t *w);           /* WIRE_FAILED: the server answered (its certificate or its HTTP was refused) */
int64_t wire_floor(const wire_t *w);          /* WIRE_UP: the floor the gateway's certificate gives (devui_floor_next) */
os_sock_t wire_sock(const wire_t *w);         /* WIRE_UP */
bool wire_ready(const wire_t *w);             /* bytes already read wait: wire_read before any wait */
#define WIRE_OK 0
#define WIRE_ERR (-1)                         /* the connection ended with no close frame */
#define WIRE_STALLED (-2)                     /* a send found no room for WIRE_SEND_MS */
#define WIRE_CLOSED (-3)                      /* the other side's close frame: *code */
#define WIRE_REFUSED (-4)                     /* a frame out of the rules or too large: close with *code */
/* What arrived, message by message, to msg; it stops when msg returns false (the connection was closed inside it). */
int wire_read(wire_t *w, bool (*msg)(void *ctx, const uint8_t *data, size_t len), void *ctx, uint16_t *code);
/* Inside msg: what was read is zeroed too once msg returns, for that message had a secret; its own memory, `data`, is msg's to
 * zero. */
void wire_wipe(wire_t *w);
int wire_send(wire_t *w, const uint8_t *data, size_t len);
int wire_ping(wire_t *w);
/* Ends it and frees it, in any state. code: the close frame's, 0 none; linger_ms: how long the other side has to take what
 * was sent, before the socket goes (a close with bytes unread would throw it away). */
void wire_close(wire_t *w, uint16_t code, uint32_t linger_ms);

/* Openings given up may still run a moment (a name that does not resolve): waits for them to end, ms at most. */
void wire_settle(uint32_t ms);

#endif /* DEVUI_PC_WIRE_H */
