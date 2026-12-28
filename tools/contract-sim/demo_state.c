/* The state of one version of the contract `demo`, made of a time and a simulation. Compiled once per version with DEMO_V: the
 * generated headers give the same names in all of them (a firmware has one), so each one gets its own here. */
#define JOIN_(a, b) a##_v##b
#define JOIN(a, b) JOIN_(a, b)
#define demo_contract JOIN(demo_contract, DEMO_V)
#define demo_contract_fields JOIN(demo_contract_fields, DEMO_V)
#define demo_contract_work JOIN(demo_contract_work, DEMO_V)
#define demo_contract_history JOIN(demo_contract_history, DEMO_V)
#if DEMO_V == 1
#include "demo_v1_contract.h"
#elif DEMO_V == 2
#include "demo_v2_contract.h"
#else
#include "demo_v3_contract.h"
#endif
#include "demo.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static devui_err_t publish(const demo_input_t *in)
{
    DemoState s;
    const double phase = fmod(in->t, in->cycle_s) / in->cycle_s;
    memset(&s, 0, sizeof s);
    s.run_s = (uint32_t)in->t;
    s.uptime_s = (uint32_t)in->t;
    s.temperature = 22.0f;
    s.humidity = 50.0f;
    s.wifi_rssi = -60;
    snprintf(s.note, sizeof s.note, "%s", in->note);
    if (in->sim != DEMO_STEADY) {
        if (phase < 0.4) { /* it heats, it cools, and it waits to heat again */
            s.temperature = (float)(20.0 + 10.0 * phase);
            s.heat.relay = true;
            s.heat.state = DEMO_HEAT_STATE_ON;
        } else {
            s.temperature = (float)(24.0 - 4.0 * (phase - 0.4) / 0.6);
            if (phase >= 0.8) {
                s.heat.state = DEMO_HEAT_STATE_WAITING;
                s.heat.wait_s = (uint16_t)ceil((1.0 - phase) * in->cycle_s);
            }
        }
    }
    if (in->sim == DEMO_NOISE) { /* every field of the screen new at each publish(): the worst case of the traffic */
        s.temperature = (float)(20.0 + (double)(in->n % 97u) * 0.2);
        s.humidity = (float)(30.0 + (double)(in->n % 31u));
        s.wifi_rssi = (int8_t)(-90 + (int)(in->n % 5u) * 8);
        s.run_s = in->n * 10u;
        snprintf(s.note, sizeof s.note, "%lu", (unsigned long)in->n);
    }
#if DEMO_V >= 2
    s.energy_wh = floor(in->t / in->cycle_s) * 0.4 * in->cycle_s + (phase < 0.4 ? phase : 0.4) * in->cycle_s;
    s.adc_raw = (uint16_t)(in->n * 7u);
#endif
    return devui_publish(&demo_contract, &s);
}

const demo_version_t JOIN(demo, DEMO_V) = {&demo_contract, publish};
