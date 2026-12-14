// The "Painel ao vivo" example in Arduino (F2 T12.1): the same page, the same messages and the same rules as
// examples/painel of the SDK (ESP-IDF). The board's readings (free heap and its minimum, the Wi-Fi's RSSI, the chip's
// temperature where it has a sensor, the uptime), one sample every periodo_ms, to the open tabs, marked as state
// (D20); a sample the SDK refuses (its queue full, the quota) is counted, never queued again: the latest wins (paused,
// the latest state goes again after DEVUI_EV_TX_READY, or a second later). A tab that opens, or comes back after a
// reconnection, gets the last AM_HISTORY samples at once, again after TX_READY when the SDK refused them. The page
// pauses and resumes with an absolute {"ao_vivo":false} and sets the period with a request ({"periodo_ms":2000}).
//
// The callbacks only copy and queue (the open tabs are counted there, with atomics, never blocking); loop() samples,
// sends and applies. The package puts the ESP-IDF example's amostras.c and json_campos.c (and its page) in this
// folder (tools/pack_arduino.py, TWINS).

#include <WiFi.h>
#include <DevUI.h>

#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>

#include "amostras.h"
#include "devui_bundle.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "json_campos.h"
#include "soc/soc_caps.h"

static const size_t MSG_CAP = 128;
static const uint32_t MSG_MAX_AGE_MS = 10000;
static const long PERIODO_MIN_MS = 500;       // the page's choices too (web/index.html)
static const long PERIODO_MAX_MS = 10000;
static const uint32_t RETRY_MS = 1000;        // a refused history or state again: after TX_READY, or this much later

struct Item {
  bool isMsg;
  uint8_t ev;
  uint8_t flags;
  uint16_t session;
  uint16_t len;
  uint32_t id;
  uint32_t conn;
  uint32_t gen;
  uint32_t atMs;
  uint8_t data[MSG_CAP];
};

static QueueHandle_t queue;
static std::atomic<unsigned> dropped{0};
static std::atomic<unsigned> gen{0};
static std::atomic<int> tabs{0};  // +1 SESSION_OPEN, -1 SESSION_CLOSE, 0 at OFFLINE (the callback's)

// loop()'s alone.
static am_history_t hist;
static am_settings_t settings = {1000, true, 0};  // periodo_ms, ao_vivo, perdidas (samples the SDK refused)
static am_pending_t waiting;                 // the tabs whose history the SDK refused
static bool statePending = false;            // the last state did not go, and no sample will carry it (paused)
static uint32_t retriedMs = 0;
static uint32_t nextMs = 0;
static char json[AM_STATE_CAP];              // the widest history fits (tests/test_amostras.c)
static Item item;

// millis() is an unsigned long: 32 bits here, so the differences below wrap as they should
static uint32_t nowMs() { return (uint32_t)millis(); }

static void post(const Item &it) {
  if (xQueueSend(queue, &it, 0) != pdTRUE) dropped++;
}

static void onMsg(const devui_msg_t *m, void *) {
  static Item it;
  memset(&it, 0, offsetof(Item, data));
  it.isMsg = true, it.flags = m->flags, it.session = m->session, it.id = m->id, it.conn = m->conn;
  it.gen = gen.load(), it.atMs = nowMs();
  if (m->len <= sizeof it.data) {
    memcpy(it.data, m->data, m->len);
    it.len = (uint16_t)m->len;
  } else {
    it.len = (uint16_t)(MSG_CAP + 1);
  }
  post(it);
}

static void onEvent(const devui_event_t *ev, void *) {
  static Item it;
  memset(&it, 0, offsetof(Item, data));
  it.ev = (uint8_t)ev->type, it.session = ev->session, it.atMs = nowMs();
  if (ev->type == DEVUI_EV_OFFLINE) {
    gen++;
    tabs = 0;  // the tabs that stay come back as SESSION_OPEN, reopened
  } else if (ev->type == DEVUI_EV_SESSION_OPEN) {
    tabs++;
  } else if (ev->type == DEVUI_EV_SESSION_CLOSE) {
    if (tabs.fetch_sub(1) <= 0) tabs = 0;
  }
  if (ev->type == DEVUI_EV_OFFLINE || ev->type == DEVUI_EV_SESSION_OPEN || ev->type == DEVUI_EV_SESSION_CLOSE ||
      ev->type == DEVUI_EV_TX_READY) {
    post(it);
  }
}

static void takeSample() {
  am_sample_t s = {};
  s.uptime_s = nowMs() / 1000;
  s.heap = ESP.getFreeHeap();
  s.heap_min = ESP.getMinFreeHeap();
  s.rssi = WiFi.status() == WL_CONNECTED ? (int16_t)WiFi.RSSI() : (int16_t)AM_NO_READING;
  s.temp_dc = AM_NO_READING;
#if SOC_TEMP_SENSOR_SUPPORTED
  float c = temperatureRead();
  if (c == c) s.temp_dc = (int16_t)(c * 10.0f + (c < 0 ? -0.5f : 0.5f));  // c == c: not NaN
#endif
  am_add(&hist, s);
}

static bool refused(devui_err_t r) { return r == ESP_ERR_NO_MEM || r == DEVUI_ERR_OVER_QUOTA; }

static void sendSample() {
  int n = am_state_json(&hist, &settings, false, json, sizeof json);
  devui_err_t r = n < 0 ? ESP_ERR_INVALID_SIZE : DevUI.send(DEVUI_ALL, json, (size_t)n, DEVUI_TEXT | DEVUI_STATE);
  statePending = refused(r);
  if (refused(r)) {
    settings.perdidas++;  // never queued again: the next sample carries the news (paused, retry() sends it again)
  } else if (r != ESP_OK && r != ESP_ERR_INVALID_STATE) {
    Serial.printf("painel: DevUI.send: %s\n", esp_err_to_name(r));
  }
}

static void sendHistory(uint16_t session) {
  int n = am_state_json(&hist, &settings, true, json, sizeof json);
  devui_err_t r = n < 0 ? ESP_ERR_INVALID_SIZE : DevUI.send(session, json, (size_t)n, DEVUI_TEXT | DEVUI_STATE);
  if (refused(r)) {  // to that tab again after TX_READY, or a second later
    if (!am_pending_add(&waiting, session)) {
      Serial.printf("painel: histórico para a sessão %u recusado, e a lista de espera cheia\n", (unsigned)session);
    }
    return;
  }
  am_pending_remove(&waiting, session);
  if (r != ESP_OK && r != ESP_ERR_INVALID_STATE) {
    Serial.printf("painel: histórico para a sessão %u: %s\n", (unsigned)session, esp_err_to_name(r));
  }
}

// What the SDK refused, again: after DEVUI_EV_TX_READY, or RETRY_MS later.
static void retry() {
  const am_pending_t snap = waiting;  // sendHistory takes out of the list the ones that went
  retriedMs = nowMs();
  for (unsigned i = 0; i < snap.n; i++) {
    unsigned before = waiting.n;
    sendHistory(snap.session[i]);
    if (waiting.n == before) break;  // refused again: the SDK's queue is still full, the rest waits too
  }
  if (statePending && !settings.ao_vivo) sendSample();
}

static void answer(const Item &it, const char *text) {
  devui_msg_t req = {};
  req.session = it.session, req.id = it.id, req.flags = it.flags, req.conn = it.conn;
  devui_err_t r = DevUI.reply(&req, text, strlen(text));
  if (r == DEVUI_ERR_STALE_REQUEST) {
    Serial.printf("painel: resposta descartada: a conexão do pedido já caiu\n");
  } else if (r != ESP_OK) {
    Serial.printf("painel: DevUI.reply: %s\n", esp_err_to_name(r));
  }
}

static void onMessage(const Item &it) {
  char b[96];
  bool request = (it.flags & DEVUI_REQUEST) != 0, v = false, changed = false;
  long p = 0;
  if (request && (it.gen != gen.load() || nowMs() - it.atMs > MSG_MAX_AGE_MS)) {
    Serial.printf("painel: pedido da sessão %u descartado: a página já desistiu dele\n", (unsigned)it.session);
    return;
  }
  if (it.len > MSG_CAP || jc_check(it.data, it.len) != 0) {
    if (request) answer(it, "{\"ok\":false,\"erro\":\"mensagem inválida\"}");
    return;
  }
  int rp = jc_int(it.data, it.len, "periodo_ms", &p);
  int rv = jc_bool(it.data, it.len, "ao_vivo", &v);
  if (rp == JC_BAD || (rp == 0 && (p < PERIODO_MIN_MS || p > PERIODO_MAX_MS)) || rv == JC_BAD) {
    snprintf(b, sizeof b, "{\"ok\":false,\"erro\":\"periodo_ms de %ld a %ld; ao_vivo true ou false\"}", PERIODO_MIN_MS,
             PERIODO_MAX_MS);
    if (request) answer(it, b);
    return;
  }
  if (rp == 0 && (uint32_t)p != settings.periodo_ms) settings.periodo_ms = (uint32_t)p, changed = true;
  if (rv == 0 && v != settings.ao_vivo) settings.ao_vivo = v, changed = true;
  if (changed) {
    Serial.printf("painel: período %lu ms, %s\n", (unsigned long)settings.periodo_ms, settings.ao_vivo ? "ao vivo" : "pausado");
  }
  if (request) {
    snprintf(b, sizeof b, "{\"ok\":true,\"periodo_ms\":%lu,\"ao_vivo\":%s}", (unsigned long)settings.periodo_ms,
             settings.ao_vivo ? "true" : "false");
    answer(it, b);
  }
  if (changed) sendSample();  // every tab sees the new settings at once, with the last sample
}

void setup() {
  Serial.begin(115200);
  queue = xQueueCreate(8, sizeof(Item));
  WiFi.setAutoReconnect(true);  // the Wi-Fi is the sketch's; the SDK reconnects to the cloud by itself
  WiFi.begin("rede", "senha");  // before DevUI.begin: the key is born with the radio on (scope §6.12)
  DevUI.onMessage(onMsg);
  DevUI.onEvent(onEvent);
  devui_err_t r = DevUI.begin(DEVUI_BUNDLE, "1.0.0");  // 1st boot: makes the key and puts the pairing code on the serial
  Serial.printf("painel: DevUI.begin: %s, device_id %s\n", esp_err_to_name(r), DevUI.deviceId());
  nextMs = nowMs();
}

void loop() {
  uint32_t wait = (int32_t)(nextMs - nowMs()) > 0 ? nextMs - nowMs() : 0;
  if ((waiting.n > 0 || statePending) && wait > RETRY_MS) wait = RETRY_MS;  // a long period does not hold the retry
  if (queue != NULL && xQueueReceive(queue, &item, pdMS_TO_TICKS(wait)) == pdTRUE) {
    if (item.isMsg) {
      onMessage(item);
    } else if (item.ev == DEVUI_EV_SESSION_OPEN) {
      sendHistory(item.session);
    } else if (item.ev == DEVUI_EV_SESSION_CLOSE) {
      am_pending_remove(&waiting, item.session);
    } else if (item.ev == DEVUI_EV_OFFLINE) {  // the tabs that stay come back as SESSION_OPEN
      waiting.n = 0, statePending = false;
    } else if (item.ev == DEVUI_EV_TX_READY) {  // the SDK's queue has room again
      retry();
    }
  }
  if ((int32_t)(nowMs() - nextMs) >= 0) {  // the period runs on time, items or not
    nextMs = nowMs() + settings.periodo_ms;
    takeSample();  // always: a tab that opens gets a full history
    if (settings.ao_vivo && tabs.load() > 0 && DevUI.status() == DEVUI_STATUS_ONLINE) sendSample();
  }
  if ((waiting.n > 0 || statePending) && DevUI.status() == DEVUI_STATUS_ONLINE && nowMs() - retriedMs >= RETRY_MS) {
    retry();  // the quota sends no TX_READY
  }
  static unsigned seen = 0;
  if (dropped.load() != seen) {
    seen = dropped.load();
    Serial.printf("painel: %u itens descartados com a fila cheia até agora\n", seen);
  }
}
