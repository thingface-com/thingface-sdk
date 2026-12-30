/* fake.h over the real engine (core/src/devui_conn_thing.c), in one thread: real.h. */
#define THING_CLOUD_OWN_SECONDS
#include "../thing_cloud.h"
#include "fake.h"

static devui_thing_t t;

#define LOOP(k) (void)(k), (void)devui_conn_thing_loop(&t)
#define WAIT(k, ms) (void)(k), (void)(ms), (void)devui_conn_thing_loop(&t)
#define EMIT(k, action, params) (began == (k) && devui_conn_thing_emit(&t, action, params))
#define DONE(k, action, answer, returns) (began == (k) && devui_conn_thing_done(&t, action, answer, returns))
#include "real.h"

static bool emit_(void *x, bool cloud, const uint8_t *d, size_t n)
{
    (void)x;
    return cloud && devui_conn_send(c, 0, 0, d, n) == DEVUI_OK;
}

static void wake(void *x)
{
    (void)x;
}

static int begin_(const devui_thing_contract_t *k, const struct devui_thing_options *o)
{
    static const devui_thing_port_t PORT = {
        {NULL, k_now, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL}, p_reply, emit_, wake, NULL, NULL, NULL};
    if (!devui_thing_abi_ok(o)) {
        return -1;
    }
    (void)started(o->key, devui_thing_version(NULL, o, NULL));
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    if (began == NULL) {
        CHECK(devui_conn_thing_init(&t, k, &PORT, 0x09090909u, 1, c->owner_gen) == DEVUI_OK);
        began = k;
    }
    CHECK(began == k);
    devui_conn_contract_attach(c, &t.k);
    return 0;
}
