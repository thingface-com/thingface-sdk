#include "contract.h"

#include "crypto.h"
#include "devui.h"

/* devui_publish (contrato-1.md, P95). In a file of its own: contract.h says why. */

static devui_conn_contract_t s_k;
static bool s_made; /* under the contract's lock */

devui_err_t devui_publish(const devui_contract_t *contract, const void *state)
{
    int rc = DEVUI_OK;
    bool made;
    if (contract == NULL || state == NULL || !contract_ready()) {
        return DEVUI_E_INVALID_ARG;
    }
    if (contract_used() != NULL && contract_used() != &s_k) {
        return DEVUI_E_INVALID_ARG; /* a schema of format 2 publishes by itself (thing.c) */
    }
    contract_lock(NULL); /* the first publish(), of two threads at once */
    made = s_made;
    if (!made) {
        struct {
            uint32_t series;
            uint16_t number;
        } r;
        if (!crypto_random(&r, sizeof r)) {
            rc = DEVUI_ERR;
        } else {
            r.series += r.series == 0 ? 1u : 0u;
            rc = devui_conn_contract_init(&s_k, contract, &contract_port, r.series, r.number, contract_owner());
        }
        s_made = rc == DEVUI_OK;
    }
    contract_unlock(NULL);
    if (rc != DEVUI_OK) {
        return rc == DEVUI_ERR ? DEVUI_E_FAIL : DEVUI_E_INVALID_ARG;
    }
    if (!made) {
        contract_use(&s_k);
    }
    return devui_conn_contract_publish(&s_k, contract, state) == DEVUI_OK ? DEVUI_OK : DEVUI_E_INVALID_ARG;
}
