#ifndef DEMO_H
#define DEMO_H

#include "devui.h"

typedef enum {
    DEMO_THERMOSTAT = 0,
    DEMO_STEADY, /* nothing changes but the counts */
    DEMO_NOISE   /* everything changes, always */
} demo_sim_t;

typedef struct {
    demo_sim_t sim;
    double t, cycle_s; /* seconds since the start, and how long a cycle of the thermostat is */
    uint32_t n;        /* the publish(), counting from 0 */
    const char *note;
} demo_input_t;

typedef struct {
    const devui_contract_t *contract;
    devui_err_t (*publish)(const demo_input_t *in);
} demo_version_t;

extern const demo_version_t demo_v1, demo_v2, demo_v3;

#endif /* DEMO_H */
