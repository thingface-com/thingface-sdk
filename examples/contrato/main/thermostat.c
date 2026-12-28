#include "thermostat.h"

#define BAND 0.3f           /* each relay goes off this far past its setpoint */
#define POWER 0.02f         /* degrees a second of a relay that is on */
#define LEAK 0.0015f        /* of the difference to the outside, each second */

void thermostat_init(thermostat_t *t, uint32_t rest_after_ms)
{
    *t = (thermostat_t){.room = 22.0f, .outside = 14.0f, .speed = 1.0f, .rest_after_ms = rest_after_ms};
    t->heat.setpoint = 20.0f;
    t->cool.setpoint = 25.0f;
}

bool thermostat_setpoints(thermostat_t *t, float heat, float cool)
{
    if (!(heat >= 5.0f && cool <= 35.0f && cool - heat >= 1.0f)) { /* a NAN is refused too */
        return false;
    }
    t->heat.setpoint = heat;
    t->cool.setpoint = cool;
    return true;
}

static void relay_step(thermostat_t *t, relay_t *r, bool wants_on, bool wants_off, uint32_t ms)
{
    r->rest_ms = r->rest_ms > ms ? r->rest_ms - ms : 0;
    if (r->on && (wants_off || t->failed)) { /* no sensor, no relay */
        r->on = false;
        r->rest_ms = t->rest_after_ms;
    } else if (!r->on && wants_on && !t->failed && r->rest_ms == 0) {
        r->on = true;
    }
}

void thermostat_step(thermostat_t *t, uint32_t ms)
{
    const float s = (float)ms / 1000.0f * t->speed;
    if (!t->fixed) {
        t->room += (t->outside - t->room) * (LEAK * s < 1.0f ? LEAK * s : 1.0f);
        t->room += (t->heat.on ? POWER * s : 0.0f) - (t->cool.on ? POWER * s : 0.0f);
    }
    relay_step(t, &t->heat, t->room < t->heat.setpoint - BAND, t->room > t->heat.setpoint + BAND, ms);
    relay_step(t, &t->cool, t->room > t->cool.setpoint + BAND, t->room < t->cool.setpoint - BAND, ms);
}
