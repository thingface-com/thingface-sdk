#include <ESP8266WiFi.h>
#include <DevUI.h>
#include "devui_bundle.h"
void onMessage(const devui_msg_t *m, void *) { DevUI.send(DEVUI_ALL, m->data, m->len); }
void setup() {
  WiFi.begin("rede", "senha");
  DevUI.onMessage(onMessage);
  DevUI.begin(DEVUI_BUNDLE, "1.0.0");   // 1º boot: gera a chave e põe o código de pareamento na serial
}
void loop() {}
