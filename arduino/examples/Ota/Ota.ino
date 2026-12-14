// The remote firmware update in Arduino (P87; T42.2 on the ESP32, T43.2 on the ESP8266): the same page, the same
// messages and the same three hooks as examples/ota of the SDK (ESP-IDF). The page turns "ocupado" (busy: a sale, a
// dose, a print) on and off, and the hooks follow it:
//
//   on_offer    busy: defer the offer (DEVUI_OTA_DEFER, the cloud offers it again a minute later); free: accept.
//   on_ready    busy: restart later (DEVUI_OTA_RESTART_LATER), and loop() restarts when the page frees it
//               (DevUIOta.restartNow); free: restart now.
//   is_healthy  the new image keeps itself only if loop() ran in the last 5 s (the ESP32; the ESP8266 has no way back
//               and never asks it).
//
// The firmware key is the portal's "Chave pública (hex)" (Product > Firmware > Firmware key), in CHAVE_FIRMWARE below
// or by -DCHAVE_FIRMWARE=\"...\"; without it the example runs without OTA. VERSAO is the version the board shows and the
// one the release carries: change it at each release (-DVERSAO=\"0.1.1\"). The guide: docs/ota.md; how to run it:
// README.md beside this file.
//
// On the ESP32 the SDK's callbacks and the hooks run in the SDK's task, on the ESP8266 in loop()'s thread: here they only
// read and write a few flags (a byte or an aligned word, written by one side: atomic on both chips) and never block.

#if defined(ARDUINO_ARCH_ESP8266)
#include <ESP8266WiFi.h>
#if defined(UMM_STATS_FULL)
#include <umm_malloc/umm_malloc_cfg.h>
#endif
#else
#include <WiFi.h>
#include "esp_heap_caps.h"
#include "esp_ota_ops.h"
#endif
#include <DevUI.h>
#include <DevUIOta.h>

#include <cstdio>
#include <cstring>

#include "devui_bundle.h"
#include "json_campos.h"

#ifndef VERSAO
#define VERSAO "0.1.0"
#endif
#ifndef CHAVE_FIRMWARE
#define CHAVE_FIRMWARE ""  // the portal's 64 hex characters
#endif

static const uint32_t DEFER_MS = 60000;     // busy: the cloud offers the release again after a minute
static const uint32_t HEARTBEAT_MS = 5000;  // is_healthy: loop() ran in the last 5 s

static bool otaOn = false;
static volatile bool busy = false;         // the page's "ocupado"; read by the hooks
static volatile bool restartOwed = false;  // on_ready said later: loop() restarts when it is free
static volatile bool tellAll = false;      // the state to every tab (a tab opened, the switch moved)
static volatile uint32_t beat = 0;         // loop()'s last turn, in ms: is_healthy
static char json[256];

static uint32_t nowMs() { return (uint32_t)millis(); }

// --- the OTA's hooks -----------------------------------------------------------------------------------------------

static int onOffer(void *, const devui_fw_offer_t *offer, uint32_t *retryAfterMs) {
  if (busy) {
    *retryAfterMs = DEFER_MS;
    Serial.printf("ota: oferta da versão %s (release %u) adiada: ocupado\n", offer->version, (unsigned)offer->release);
    return DEVUI_OTA_DEFER;
  }
  Serial.printf("ota: oferta da versão %s (release %u, %u B) aceita\n", offer->version, (unsigned)offer->release,
                (unsigned)offer->size);
  return DEVUI_OTA_ACCEPT;
}

static int onReady(void *, uint32_t release) {
  if (busy) {
    restartOwed = true;
    Serial.printf("ota: release %u conferida e promovida; o reinício espera o fim do trabalho\n", (unsigned)release);
    return DEVUI_OTA_RESTART_LATER;
  }
  Serial.printf("ota: release %u conferida e promovida; reiniciando\n", (unsigned)release);
  return DEVUI_OTA_RESTART_NOW;
}

static bool isHealthy(void *) {
  bool ok = nowMs() - beat < HEARTBEAT_MS;
  Serial.printf("ota: a imagem nova está %s\n", ok ? "saudável: fica" : "sem o loop(): volta à anterior");
  return ok;
}

// --- the state -----------------------------------------------------------------------------------------------------

static const char *phaseName(devui_ota_phase_t p) {
  switch (p) {
    case DEVUI_OTA_DOWNLOADING: return "baixando";
    case DEVUI_OTA_PROMOTED: return "pronta";
    case DEVUI_OTA_CONFIRMING: return "confirmando";
    default: return "ociosa";
  }
}

static const char *partition() {
#if defined(ARDUINO_ARCH_ESP8266)
  return "-";  // no partition table: the sketch runs from 0x0, and the eboot copies the new one there
#else
  const esp_partition_t *run = esp_ota_get_running_partition();
  return run != nullptr ? run->label : "?";
#endif
}

// The whole state as JSON (absolute, D20), the IDF example's: what runs, where the update is, the page's switch.
static int stateJson(bool replyOk) {
  int n = snprintf(json, sizeof json,
                   "{%s\"versao\":\"%s\",\"particao\":\"%s\",\"ota\":%s,\"fase\":\"%s\",\"ocupado\":%s,"
                   "\"reinicio_pendente\":%s}",
                   replyOk ? "\"ok\":true," : "", VERSAO, partition(), otaOn ? "true" : "false",
                   phaseName(DevUIOta.state()), busy ? "true" : "false", restartOwed ? "true" : "false");
  return n > 0 && (size_t)n < sizeof json ? n : -1;
}

// The heap at each step of the update, on the serial: during the download the ESP32 has a second TLS session open and
// the ESP8266 the Updater's buffer of 4 KB (docs/ota.md). On the ESP8266 the lowest since the boot needs
// -DUMM_STATS_FULL and the largest block UMM_INFO (the core's options: -DUMM_INFO -DUMM_STATS_FULL); without them, 0.
static void heapLine(devui_ota_phase_t p) {
#if defined(ARDUINO_ARCH_ESP8266)
  unsigned low = 0, block = 0;
#if defined(UMM_STATS_FULL)
  low = (unsigned)umm_free_heap_size_min();
#endif
#if defined(UMM_INFO)
  block = (unsigned)ESP.getMaxFreeBlockSize();
#endif
  Serial.printf("ota: fase %s, heap livre %u B, mínimo %u B, maior bloco %u B\n", phaseName(p),
                (unsigned)ESP.getFreeHeap(), low, block);
#else
  Serial.printf("ota: fase %s, heap livre %u B, mínimo %u B, maior bloco %u B\n", phaseName(p),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
                (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
#endif
}

// {"ocupado":true|false}, by request; the answer is the state with "ok":true, and every tab gets it after
static void onMsg(const devui_msg_t *m, void *) {
  bool b;
  if (jc_bool(m->data, m->len, "ocupado", &b) != 0) {
    static const char no[] = "{\"ok\":false,\"erro\":\"esperado {\\\"ocupado\\\":true|false}\"}";
    if (m->flags & DEVUI_REQUEST) (void)DevUI.reply(m, no, sizeof no - 1);
    return;
  }
  busy = b;
  Serial.printf("ota: %s\n", b ? "ocupado: as ofertas esperam, e o reinício também" : "livre");
  if (m->flags & DEVUI_REQUEST) {
    int n = stateJson(true);
    if (n > 0) (void)DevUI.reply(m, json, (size_t)n);  // in the callback: devui_reply's own rule
  }
  tellAll = true;
}

static void onEvent(const devui_event_t *ev, void *) {
  if (ev->type == DEVUI_EV_SESSION_OPEN) tellAll = true;  // a tab opened, or came back after a reconnection
}

void setup() {
  Serial.begin(115200);
  beat = nowMs();
  WiFi.begin("rede", "senha");  // before DevUI.begin: the key is born with the radio on (scope §6.12)

  // The OTA before DevUI.begin: the ring of the portal's hex, and the three hooks. An empty or wrong key is refused
  // (ESP_ERR_INVALID_ARG, said on the serial), and the example goes on without OTA.
  devui_ota_hooks_t hooks = {};
  hooks.on_offer = onOffer;
  hooks.on_ready = onReady;
  hooks.is_healthy = isHealthy;
  devui_err_t r = DevUIOta.begin(CHAVE_FIRMWARE, &hooks);
  otaOn = r == ESP_OK;
  if (!otaOn) Serial.printf("ota: sem OTA (%s): o exemplo segue sem atualização remota\n", esp_err_to_name(r));

  const DevUIBundle ui = DEVUI_BUNDLE;
  devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
  cfg.bundle = ui.bundle, cfg.bundle_size = ui.bundle_size;
  cfg.manifest = ui.manifest, cfg.manifest_size = ui.manifest_size;
  cfg.fw_version = VERSAO;  // the version the portal shows, and the release's
  DevUI.onMessage(onMsg);
  DevUI.onEvent(onEvent);
  DevUI.begin(cfg);
  Serial.printf("ota: versão %s, partição %s, device_id %s\n", VERSAO, partition(), DevUI.deviceId());
#if !defined(ARDUINO_ARCH_ESP8266)
  // a new image waits here as "pendente" until the SDK confirms it (60 s after the HELLO_ACK and is_healthy): the
  // core did not confirm it at the boot (the library's verifyRollbackLater, docs/ota.md "Arduino-ESP32")
  esp_ota_img_states_t st;
  if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) == ESP_OK) {
    Serial.printf("ota: estado da imagem: %s\n", st == ESP_OTA_IMG_PENDING_VERIFY ? "pendente (espera a confirmação)"
                                                 : st == ESP_OTA_IMG_VALID        ? "válida"
                                                                                  : "outro");
  }
#endif
  heapLine(DevUIOta.state());
}

void loop() {
  static devui_ota_phase_t told = DEVUI_OTA_IDLE;
  beat = nowMs();
  // the restart on_ready left for later: now that the work is over
  if (restartOwed && !busy) {
    Serial.println("ota: livre: reiniciando na imagem nova");
    if (DevUIOta.restartNow() != ESP_OK) restartOwed = false;  // nothing waits any more
  }
  if (DevUIOta.state() != told) {  // the update moved: every tab sees it, and the serial the heap
    told = DevUIOta.state();
    tellAll = true;
    heapLine(told);
  }
  if (tellAll) {
    int n = stateJson(false);
    // offline is no error, and a full way out tries again at the next turn
    if (n > 0 && DevUI.send(DEVUI_ALL, json, (size_t)n, DEVUI_TEXT | DEVUI_STATE) != ESP_ERR_NO_MEM) tellAll = false;
  }
  delay(50);
}
