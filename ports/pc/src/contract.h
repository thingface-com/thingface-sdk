#ifndef DEVUI_PC_CONTRACT_H
#define DEVUI_PC_CONTRACT_H

/* Between devui.c and contract.c. The binary contract (P95) lives in contract.c, the only file of the port that names its
 * engine: a program linked with the static library that never calls devui_publish does not carry it. */

#include "devui/devui_conn_contract.h"

bool contract_ready(void);        /* the library is set up (devui.c's once) */
void contract_lock(void *ctx);    /* the engine's, never taken with the port's own mutex held */
void contract_unlock(void *ctx);
uint32_t contract_owner(void);    /* the owner's generation, as the connection knows it; 0 before devui_start */
void contract_use(devui_conn_contract_t *k); /* from now on, on this connection and on the next ones */
extern const devui_conn_contract_port_t contract_port;

#endif /* DEVUI_PC_CONTRACT_H */
