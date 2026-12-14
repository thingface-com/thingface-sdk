/* Improv Serial in the example (F1 T2.17; scope §6.11, Q16): since 25/11/2026 the SDK's devui_improv component
 * (ports/esp-idf/devui_improv: the Wi-Fi it is given, the redirect URL of the pairing code, the trust order brought by
 * the serial). The example hands it the serial's other lines: the test controls (controls.c) in the test firmware. */

#include "improv.h"

#if CONFIG_EXAMPLE_IMPROV
#include "controls.h"
#include "devui_improv.h"

static void line(const char *l)
{
#if CONFIG_DEVUI_TEST_HOOKS
    controls_command(l);
#else
    (void)l;
#endif
}

void improv_start(void)
{
    devui_improv_start(line);
}
#endif /* CONFIG_EXAMPLE_IMPROV */
