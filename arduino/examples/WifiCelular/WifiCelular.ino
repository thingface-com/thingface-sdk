// "Wi-Fi pelo celular" (proposal 2026-12-17-wifi-pelo-celular of the hub; docs/wifi-pelo-celular.md): the board's
// Wi-Fi set up from a phone, with no cable, no computer and no app. No WiFi.begin here: DevUIWifi runs the station.
//
// With no network stored, or with the stored one away for 2 minutes, the board opens a network of its own and prints
// its Wi-Fi QR on the serial in characters (DevUIQr); a phone that reads it joins, opens the board's page by itself,
// picks the home network and gives the password. Online, the pairing link goes to the serial as a QR too. A product
// with a screen draws the same QRs there (examples/QrNaTela).

#include <DevUI.h>
#include <DevUIQr.h>
#include <DevUIWifi.h>

#include "devui_bundle.h"

// DevUIWifi's callback runs in its own task: print and return
void onSetup(const devui_wifi_setup_event_t *ev, void *) {
  switch (ev->kind) {
    case DEVUI_WIFI_SETUP_OPEN:
      Serial.printf("\nRede da placa: %s\n", ev->ap_ssid);
      DevUIQr::print(ev->qr_text, Serial);
      Serial.println("Aponte a câmera do celular para o QR acima: a página da placa abre sozinha.");
      break;
    case DEVUI_WIFI_SETUP_TRYING: Serial.printf("testando a rede %s\n", ev->ssid); break;
    case DEVUI_WIFI_SETUP_WRONG_PASSWORD: Serial.printf("a rede %s recusou a senha\n", ev->ssid); break;
    case DEVUI_WIFI_SETUP_NO_ANSWER: Serial.printf("a rede %s não respondeu\n", ev->ssid); break;
    case DEVUI_WIFI_SETUP_CONNECTED: Serial.printf("na rede %s: conectando ao ThingFace\n", ev->ssid); break;
    case DEVUI_WIFI_SETUP_NO_INTERNET: Serial.printf("na rede %s, mas sem internet\n", ev->ssid); break;
    case DEVUI_WIFI_SETUP_JOINED: Serial.printf("na rede %s e na nuvem\n", ev->ssid); break;
    case DEVUI_WIFI_SETUP_CLOSED: Serial.println("rede da placa fechada"); break;
    default: break;
  }
}

void onMessage(const devui_msg_t *m, void *) { DevUI.send(DEVUI_ALL, m->data, m->len); }

void onEvent(const devui_event_t *ev, void *) {
  DevUIWifi.onEvent(ev);  // the cloud's answer turns the page into "Pronto"; the pairing link goes to it
  if (ev->type == DEVUI_EV_PAIR_CODE && ev->pair_url != nullptr) {
    Serial.printf("\nPareamento: %s\n", ev->pair_url);
    DevUIQr::print(ev->pair_url, Serial);
  }
}

void setup() {
  Serial.begin(115200);
  // before DevUI.begin: the key is born with the radio on, and DevUIWifi starts it
  DevUIWifi.begin("Wi-Fi pelo celular", "ThingFace", onSetup);
  DevUI.onMessage(onMessage);
  DevUI.onEvent(onEvent);
  DevUI.begin(DEVUI_BUNDLE, "1.0.0");
}

// every 5 s the heap, for the cost of the board's network (open, a phone on the page, the TLS of the cloud)
void loop() {
  delay(5000);
  Serial.printf("heap livre %u, mínimo desde o boot %u, rede da placa %s\n", (unsigned)ESP.getFreeHeap(),
                (unsigned)ESP.getMinFreeHeap(), DevUIWifi.isOpen() ? "aberta" : "fechada");
}
