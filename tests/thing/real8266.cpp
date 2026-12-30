/* fake.h over the real engine in the port of the ESP8266 (arduino/src/devui_8266_contract.h, Thing): real.h. */
#define THING_CLOUD_OWN_SECONDS
#include "../arduino/thing8266_host.h"

#include "fake.h"

#define LOOP(k) (void)Th::loop(k)
#define WAIT(k, ms) Th::wait(k, ms)
#define EMIT(k, action, params) Th::send(k, action, params)
#define DONE(k, action, answer, returns) Th::done(k, action, answer, returns)
#include "real.h"

static devui_err_t start_seen(const devui_config_t *k)
{
    (void)started(k->project_key, k->fw_version);
    return start_(k);
}

static int begin_(const devui_thing_contract_t *k, const struct devui_thing_options *o)
{
    devui_thing_options x = *o;
    g_running = false; /* as after a devui_stop */
    x.config = nullptr; /* the test's is not a devui_config_t */
    const int rc = Th::begin(k, &x, start_seen, devui_config_t{});
    began = rc == ESP_OK ? k : began;
    return rc;
}
