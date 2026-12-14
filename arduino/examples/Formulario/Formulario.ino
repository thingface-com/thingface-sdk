// The "Formulário" example in Arduino (F2 T12.1): the same page, the same messages and the same rules as
// examples/formulario of the SDK (ESP-IDF). The board's settings (a name, an interval, an alarm's threshold and the
// alarm on or off) live in the NVS (Preferences); the page sends the whole form as one request with the revision it
// was filled from, and says "salvo" only with the board's answer, after it wrote the flash. A refused field is named;
// a form filled before another tab saved is refused as a conflict, and the tab gets the current values.
//
// The state ({"config":{...},"rev":N}, marked as state, D20) goes to a tab as it opens and to all after each save.
// The callbacks only copy and queue; loop() checks, saves, answers and sends. The package puts the ESP-IDF
// example's form.c and json_campos.c (and its page) in this folder (tools/pack_arduino.py, TWINS).

#include <WiFi.h>
#include <DevUI.h>
#include <Preferences.h>

#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>

#include "devui_bundle.h"
#include "form.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

static const size_t MSG_CAP = 512;            // a bigger message is refused, never cut
static const uint32_t MSG_MAX_AGE_MS = 10000;  // the lib's TIMEOUT: a request older than this is dropped
static const char *NVS_NS = "formulario";      // the sketch's namespace in the nvs, never the SDK's partition devui
static const char *NVS_KEY = "config";
static const uint32_t SAVED_VERSION = 1;       // of the blob below: another version is ignored

struct Item {
  bool isMsg;
  uint8_t ev;
  uint8_t flags;
  uint16_t session;
  uint16_t len;  // message: its bytes in data, or MSG_CAP + 1 when it did not fit
  uint32_t id;
  uint32_t conn;
  uint32_t gen;
  uint32_t atMs;
  uint8_t data[MSG_CAP];
};

// What the flash keeps: one blob, so a save is all the fields or none.
struct Saved {
  uint32_t version;
  uint32_t rev;
  form_config_t config;
};

static QueueHandle_t queue;
static std::atomic<unsigned> dropped{0};
static std::atomic<unsigned> gen{0};

static Saved st;  // loop()'s alone (setup() fills it before DevUI.begin)
static bool resend = false;
static char json[512];
static Item item;

// millis() is an unsigned long: 32 bits here, so the differences below wrap as they should
static uint32_t nowMs() { return (uint32_t)millis(); }

static void post(const Item &it) {
  if (xQueueSend(queue, &it, 0) != pdTRUE) dropped++;
}

static void onMsg(const devui_msg_t *m, void *) {
  static Item it;  // the SDK's task only: off its stack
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
  if (ev->type == DEVUI_EV_OFFLINE) gen++;
  if (ev->type == DEVUI_EV_OFFLINE || ev->type == DEVUI_EV_SESSION_OPEN || ev->type == DEVUI_EV_TX_READY) post(it);
}

static void load() {
  Preferences p;
  Saved s;
  size_t got = 0;
  if (p.begin(NVS_NS, true)) {
    got = p.getBytes(NVS_KEY, &s, sizeof s);
    p.end();
  }
  if (got == sizeof s && s.version == SAVED_VERSION && form_valid(&s.config)) {
    st = s;
    Serial.printf("formulario: configuração da flash: \"%s\", revisão %u\n", st.config.nome, (unsigned)st.rev);
    return;
  }
  st.version = SAVED_VERSION, st.rev = 0;
  form_defaults(&st.config);
  Serial.printf("formulario: configuração padrão\n");
}

static bool save(const Saved &s) {
  Preferences p;
  if (!p.begin(NVS_NS, false)) return false;
  bool ok = p.putBytes(NVS_KEY, &s, sizeof s) == sizeof s;
  p.end();
  return ok;
}

static void tell(uint16_t session) {
  int n = form_state_json(&st.config, st.rev, json, sizeof json);
  devui_err_t r = n < 0 ? ESP_ERR_INVALID_SIZE : DevUI.send(session, json, (size_t)n, DEVUI_TEXT | DEVUI_STATE);
  if (r == ESP_OK) {
    resend = resend && session != DEVUI_ALL;
  } else if (r == ESP_ERR_NO_MEM || r == DEVUI_ERR_OVER_QUOTA) {
    resend = true;  // the latest state to all after DEVUI_EV_TX_READY, or in a second (the quota)
  } else if (r != ESP_ERR_INVALID_STATE) {
    Serial.printf("formulario: DevUI.send: %s\n", esp_err_to_name(r));
  }
}

static void answer(const Item &it, const char *text) {
  devui_msg_t req = {};
  req.session = it.session, req.id = it.id, req.flags = it.flags, req.conn = it.conn;
  devui_err_t r = DevUI.reply(&req, text, strlen(text));
  if (r == DEVUI_ERR_STALE_REQUEST) {
    Serial.printf("formulario: resposta descartada: a conexão do pedido já caiu\n");
  } else if (r != ESP_OK) {
    Serial.printf("formulario: DevUI.reply: %s\n", esp_err_to_name(r));
  }
}

static void onMessage(const Item &it) {
  char b[FORM_ERROS_CAP + 32];
  char erros[FORM_ERROS_CAP];
  Saved next = st;
  long rev = 0;
  if (!(it.flags & DEVUI_REQUEST)) {  // the page saves only by request: it needs the answer to say "salvo"
    Serial.printf("formulario: mensagem sem pedido ignorada (sessão %u)\n", (unsigned)it.session);
    return;
  }
  if (it.gen != gen.load() || nowMs() - it.atMs > MSG_MAX_AGE_MS) {  // the page was told it failed
    Serial.printf("formulario: pedido da sessão %u descartado: a página já desistiu dele\n", (unsigned)it.session);
    return;
  }
  if (it.len > MSG_CAP) {
    answer(it, "{\"ok\":false,\"erros\":{\"mensagem\":\"grande demais\"}}");
    return;
  }
  if (form_parse(it.data, it.len, &next.config, &rev, erros, sizeof erros) != 0) {
    snprintf(b, sizeof b, "{\"ok\":false,\"erros\":%s}", erros);
    Serial.printf("formulario: formulário recusado: %s\n", erros);
    answer(it, b);
    return;
  }
  if ((uint32_t)rev != st.rev) {  // another tab saved after this one was filled: nothing changes
    snprintf(b, sizeof b, "{\"ok\":false,\"conflito\":true,\"rev\":%u}", (unsigned)st.rev);
    answer(it, b);
    tell(it.session);
    return;
  }
  next.rev = st.rev + 1;
  if (!save(next)) {  // nothing applied: the flash still has the earlier blob
    answer(it, "{\"ok\":false,\"erros\":{\"mensagem\":\"flash: a gravação falhou\"}}");
    return;
  }
  st = next;
  Serial.printf("formulario: salvo: \"%s\", %ld s, %ld °C, alarme %s (revisão %u)\n", st.config.nome,
                (long)st.config.intervalo_s, (long)st.config.limite_c, st.config.alarme ? "ligado" : "desligado",
                (unsigned)st.rev);
  snprintf(b, sizeof b, "{\"ok\":true,\"rev\":%u}", (unsigned)st.rev);
  answer(it, b);
  tell(DEVUI_ALL);
}

void setup() {
  Serial.begin(115200);
  load();
  queue = xQueueCreate(8, sizeof(Item));
  WiFi.setAutoReconnect(true);  // the Wi-Fi is the sketch's; the SDK reconnects to the cloud by itself
  WiFi.begin("rede", "senha");  // before DevUI.begin: the key is born with the radio on (scope §6.12)
  DevUI.onMessage(onMsg);
  DevUI.onEvent(onEvent);
  devui_err_t r = DevUI.begin(DEVUI_BUNDLE, "1.0.0");  // 1st boot: makes the key and puts the pairing code on the serial
  Serial.printf("formulario: DevUI.begin: %s, device_id %s\n", esp_err_to_name(r), DevUI.deviceId());
}

void loop() {
  if (queue != NULL && xQueueReceive(queue, &item, pdMS_TO_TICKS(1000)) == pdTRUE) {
    if (item.isMsg) {
      onMessage(item);
    } else if (item.ev == DEVUI_EV_SESSION_OPEN) {
      tell(item.session);
    } else if (item.ev == DEVUI_EV_OFFLINE) {
      resend = false;
    }
  }
  if (resend && DevUI.status() == DEVUI_STATUS_ONLINE) tell(DEVUI_ALL);
  static unsigned seen = 0;
  if (dropped.load() != seen) {
    seen = dropped.load();
    Serial.printf("formulario: %u itens descartados com a fila cheia até agora\n", seen);
  }
}
