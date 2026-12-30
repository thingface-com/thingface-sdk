#include "contract.h"

#include "crypto.h"
#include "devui.h"
#include "devui/devui_conn_thing.h"
#include "devui/devui_local_lib.h"
#include "os.h"
#include "page.h"

#include <stdlib.h>
#include <string.h>

/* devui_thing_* (contrato-2.md; devui_thing.h), what the generated header calls. In a file of its own: contract.h says why.
 * One thread of the program calls them, but for the wait's end, which is the SDK's. */

void devui_pc_log(int level, const char *msg); /* devui.c */

static devui_thing_t s_t;
static const devui_thing_contract_t *s_c; /* NULL until devui_thing_begin made the engine */
static os_mutex_t *s_mu;                  /* s_came */
static os_cond_t *s_wait;
static bool s_came;

static bool p_emit(void *ctx, bool cloud, const uint8_t *data, size_t len)
{
    (void)ctx;
    return contract_send(cloud, data, len);
}

static void p_wake_sdk(void *ctx)
{
    (void)ctx;
    contract_wake();
}

static void p_wake_program(void *ctx)
{
    (void)ctx;
    os_mutex_lock(s_mu);
    s_came = true;
    os_cond_broadcast(s_wait);
    os_mutex_unlock(s_mu);
}

static void p_wipe(void *ctx)
{
    (void)ctx;
    contract_wipe();
}

static devui_err_t make(const devui_thing_contract_t *c)
{
    static devui_thing_port_t port; /* the contract's own, and what is only a schema's */
    struct {
        uint32_t series;
        uint16_t number;
    } r;
    s_mu = s_mu != NULL ? s_mu : os_mutex_new();
    s_wait = s_wait != NULL ? s_wait : os_cond_new();
    if (s_mu == NULL || s_wait == NULL) {
        return DEVUI_E_NO_MEM;
    }
    if (!crypto_random(&r, sizeof r)) {
        return DEVUI_E_FAIL;
    }
    port.contract = contract_port;
    port.reply = contract_reply;
    port.emit = p_emit;
    port.wake_sdk = p_wake_sdk;
    port.wake_program = p_wake_program;
    port.wipe = p_wipe;
    if (devui_conn_thing_init(&s_t, c, &port, r.series, r.number, contract_owner()) != DEVUI_OK) {
        return DEVUI_E_INVALID_ARG;
    }
    s_c = c;
    page_lib(DEVUI_LOCAL_R_LIB_THING, devui_local_thing_gz, devui_local_thing_gz_len, devui_local_thing_sha256);
    page_lib(DEVUI_LOCAL_R_LIB_BIND, devui_local_bind_gz, devui_local_bind_gz_len, devui_local_bind_sha256);
    contract_use(&s_t.k); /* devui_start hands it to the connection, before the HELLO */
    return DEVUI_OK;
}

int devui_thing_begin(const devui_thing_contract_t *c, const struct devui_thing_options *o)
{
    const devui_config_t standard = DEVUI_CONFIG_DEFAULT();
    const devui_config_t *in = &standard;
    /* the program's configuration as it is, of an older header or of a newer one: devui_start is who reads it */
    size_t size;
    devui_config_t *cfg;
    devui_err_t rc = DEVUI_OK;
    if (c == NULL || o == NULL || !contract_ready()) {
        return DEVUI_E_INVALID_ARG;
    }
    if (!devui_thing_abi_ok(o)) { /* the library and the program are not always built together */
        devui_pc_log(DEVUI_LOG_LEVEL_ERROR, DEVUI_THING_ABI_TEXT);
        return DEVUI_E_INVALID_ARG;
    }
    in = o->config != NULL ? (const devui_config_t *)o->config : in;
    size = in->struct_size > sizeof standard && in->struct_size <= 65536u ? in->struct_size : sizeof standard;
    if (devui_status() != DEVUI_STATUS_STOPPED) { /* the HELLO that announces the schema may have gone */
        devui_pc_log(DEVUI_LOG_LEVEL_ERROR, "o begin do esquema com o SDK já iniciado: ele substitui o devui_start, chame só ele");
        return DEVUI_E_INVALID_STATE;
    }
    if (s_c != c && contract_used() != NULL) {
        devui_pc_log(DEVUI_LOG_LEVEL_ERROR, "um programa tem um esquema só, com um objeto só: inclua o .h gerado num arquivo só "
                                            "(ou não junte C e C++ nele), e não use devui_publish com outro contrato");
        return DEVUI_E_INVALID_STATE;
    }
    if (s_c == NULL) {
        rc = make(c);
    }
    cfg = rc == DEVUI_OK ? (devui_config_t *)calloc(1, size) : NULL;
    if (cfg == NULL) {
        return rc != DEVUI_OK ? rc : DEVUI_E_NO_MEM;
    }
    memcpy(cfg, in, in->struct_size < size ? in->struct_size : size);
    cfg->project_key = o->key != NULL ? o->key : cfg->project_key;
    cfg->fw_version = devui_thing_version(cfg->fw_version, o, NULL);
    rc = devui_start(cfg);
    free(cfg);
    return rc;
}

void devui_thing_loop(const devui_thing_contract_t *c)
{
    if (c != NULL && c == s_c) { /* and not before the begin */
        (void)devui_conn_thing_loop(&s_t);
    }
}

void devui_thing_wait(const devui_thing_contract_t *c, uint32_t wait_ms)
{
    const uint64_t end = os_mono_ms() + wait_ms;
    uint64_t now;
    bool came = true;
    if (c == NULL || c != s_c) {
        os_sleep_ms(wait_ms);
        return;
    }
    while (came && !devui_conn_thing_loop(&s_t)) { /* a request ends the sleep, and one that a loop served before leaves it said */
        os_mutex_lock(s_mu);
        while (!s_came && (now = os_mono_ms()) < end) {
            (void)os_cond_wait_ms(s_wait, s_mu, (uint32_t)(end - now));
        }
        came = s_came;
        s_came = false;
        os_mutex_unlock(s_mu);
    }
}

bool devui_thing_emit(const devui_thing_contract_t *c, uint8_t action, const void *params)
{
    return c != NULL && c == s_c && devui_conn_thing_emit(&s_t, action, params);
}

bool devui_thing_done(const devui_thing_contract_t *c, uint8_t action, uint16_t answer, const void *returns)
{
    return c != NULL && c == s_c && devui_conn_thing_done(&s_t, action, answer, returns);
}

uint32_t devui_thing_now_s(void)
{
    return (uint32_t)(os_mono_ms() / 1000u);
}
