#ifndef DEVUI_PC_CONTRACT_H
#define DEVUI_PC_CONTRACT_H

/* Between devui.c and contract.c. The binary contract (P95) lives in contract.c, the only file of the port that names its
 * engine: a program linked with the static library that never calls devui_publish does not carry it. And a schema of format 2
 * (contrato-2.md) in thing.c, the only one that names devui_conn_thing.h, the same way. */

#include "devui/devui_conn_contract.h"

bool contract_ready(void);        /* the library is set up (devui.c's once) */
void contract_lock(void *ctx);    /* the engine's, never taken with the port's own mutex held */
void contract_unlock(void *ctx);
uint32_t contract_owner(void);    /* the owner's generation, as the connection knows it; 0 before devui_start */
void contract_use(devui_conn_contract_t *k); /* from now on, on this connection and on the next ones */
extern const devui_conn_contract_port_t contract_port;
devui_conn_contract_t *contract_used(void); /* the one in use; NULL: none yet */

/* For thing.c. contract_reply: in the SDK's thread, into the core at once, in the room and in the quota of the program's own
 * answers (devui_conn_thing.h, `reply`). contract_send: to the pages of the cloud and of the machine itself, or only to
 * these. contract_wake: the SDK's thread takes its turn.
 * contract_wipe: in the SDK's thread, inside a message that had a secret: no copy of it stays in the reading buffers. */
int contract_reply(void *ctx, uint32_t conn, uint16_t session, uint32_t id, uint8_t flags, const uint8_t *data, size_t len);
bool contract_send(bool cloud, const uint8_t *data, size_t len);
void contract_wake(void);
void contract_wipe(void);

#endif /* DEVUI_PC_CONTRACT_H */
