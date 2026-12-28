/* The simulated thermostat: a room, a heater and a cooler. No ESP-IDF header. */
#ifndef THERMOSTAT_H
#define THERMOSTAT_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool on;
    float setpoint;
    uint32_t rest_ms; /* what is left of the rest before it may go on again */
} relay_t;

typedef struct {
    float room;    /* the room's temperature */
    float outside; /* where the room goes with both relays off */
    float speed;   /* simulated seconds in one real second */
    bool fixed;    /* the temperature is the one of the serial, and the relays do not change it */
    bool failed;   /* the sensor is out */
    relay_t heat, cool;
    uint32_t rest_after_ms;
} thermostat_t;

void thermostat_init(thermostat_t *t, uint32_t rest_after_ms);
/* Heat goes on below its setpoint and cool above its own; refused (false) when they are closer than 1 degree, out of 5 to 35
 * or not numbers. */
bool thermostat_setpoints(thermostat_t *t, float heat, float cool);
void thermostat_step(thermostat_t *t, uint32_t ms);

#endif /* THERMOSTAT_H */
