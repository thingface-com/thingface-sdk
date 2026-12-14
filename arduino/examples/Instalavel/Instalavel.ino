// "Instalável" (25/11/2026): the shape of a community project's firmware, one any ThingFace user flashes from the
// app (the hub's proposal 2026-11-25-dispositivos-da-comunidade). No Wi-Fi in the code: after flashing, the portal
// gives the network over the cable by Improv Serial (DevUIImprov), reads the pairing code from the serial and pairs the
// board to whoever installed it. The same page and messages as Hello: what the page sends comes back to every tab.
//
// For the community: publish the release with its flash pack (devui firmware publish --flash-pack <build folder>),
// then open the product in the console's Comunidade tab.

#include <WiFi.h>
#include <DevUI.h>
#include <DevUIImprov.h>

#include "devui_bundle.h"

void onMessage(const devui_msg_t *m, void *) { DevUI.send(DEVUI_ALL, m->data, m->len); }

// the pairing code and its URL go to Improv (the portal's "Visit device" link), and the owner when it is paired
void onEvent(const devui_event_t *ev, void *) { DevUIImprov.onEvent(ev); }

void setup() {
  Serial.begin(115200);
  WiFi.mode(WIFI_STA);
  WiFi.begin();  // the network given before by Improv, kept by the core; none on a board just flashed
  DevUIImprov.begin(Serial, "Instalavel");
  DevUI.onMessage(onMessage);
  DevUI.onEvent(onEvent);
  DevUI.begin(DEVUI_BUNDLE, "1.0.0");  // 1st boot: makes the key and puts the pairing code on the serial
}

void loop() { DevUIImprov.loop(); }
